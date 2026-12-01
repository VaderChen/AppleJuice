/* 靜態游標只向驅動要求單列，由客體管理列集、書籤和綁定緩衝區。 */
typedef struct CursorColumn {
    struct CursorColumn *next;
    SQLUSMALLINT index;
    SQLSMALLINT type,storage_type;
    SQLLEN capacity,indicator,*app_indicator;
    SIZE_T width,offset;
    void *app;
    BYTE *scratch;
} CursorColumn;
typedef struct CursorProblem {
    struct CursorProblem *next;
    SQLLEN row;
    DriverDiagnostics records;
} CursorProblem;
typedef struct ClientCursor {
    CursorColumn *columns;
    DmHandle *transaction_next;
    SQLULEN array_size,bind_type,bookmarks,type,retrieve,*bind_offset;
    SQLLEN count,start,used,selected;
    StatementOp fetch_api;
    BOOL eof,staged,raw_closed,select_query;
    BYTE *memory,*row;
    SIZE_T stride,capacity;
    HANDLE file;
    WCHAR *query,*candidate;
    BOOL has_candidate;
    SQLHSTMT reader;
    SQLLEN reader_row;
    SQLLEN reader_remaining;
    enum {reader_idle,reader_execute,reader_fetch,reader_ready} reader_phase;
    void *reader_args;
    DriverText reader_text;
    CursorProblem *problems;
    DriverDiagnostics failed_fetch;
} ClientCursor;
static const DmError cursor_change={L"01S02",L"01S02",L"[AppleJuice][ODBC Cursor Library] Option value changed"};
static const DmError cursor_bookmark={L"HY111",L"S1111",L"[AppleJuice][ODBC Cursor Library] Invalid bookmark value"};
static const DmError cursor_column_type={L"HY003",L"S1003",L"[AppleJuice][ODBC Cursor Library] Invalid application buffer type"};
static const DmError cursor_column_index={L"07009",L"S1002",L"[AppleJuice][ODBC Cursor Library] Invalid column number"};
static const DmError cursor_io={L"HY000",L"S1000",L"[AppleJuice][ODBC Cursor Library] Unable to access the cursor cache file"};
static inline void cursor_copy(void *dst,const void *src,SIZE_T n){
    if(!n)return;
    if(__builtin_constant_p(n) && n<=16){BYTE *d=dst;const BYTE *p=src;for(SIZE_T i=0;i<n;++i)d[i]=p[i];}
    else __asm__ volatile("rep movsb" : "+D"(dst),"+S"(src),"+c"(n) : : "memory");
}
static void choose_client_cursor(DmHandle *d){
    ConnectionSetting *setting=find_setting(d,SQL_ATTR_ODBC_CURSORS);
    SQLULEN mode=setting?setting->number:SQL_CUR_DEFAULT;
    d->client_cursors=mode==SQL_CUR_USE_ODBC;
    if(mode==SQL_CUR_USE_DRIVER)return;
    BOOL wide=d->binding->unicode;
    __typeof__(&SQLGetInfo) get=(__typeof__(&SQLGetInfo))(uintptr_t)
        text_proc(d->binding->library,&wide,"SQLGetInfo","SQLGetInfoA","SQLGetInfoW");
    if(mode==SQL_CUR_USE_IF_NEEDED){
        SQLUINTEGER flags=0;
        d->client_cursors=!get || !SQL_SUCCEEDED(get(d->raw,SQL_FETCH_DIRECTION,&flags,sizeof(flags),NULL)) ||
                          !(flags&SQL_FD_FETCH_PRIOR);
    }
    d->cursor_commit=d->cursor_rollback=SQL_CB_PRESERVE;
    if(d->client_cursors && get){
        SQLUSMALLINT which[]={SQL_CURSOR_COMMIT_BEHAVIOR,SQL_CURSOR_ROLLBACK_BEHAVIOR};
        SQLUSMALLINT *behavior[]={&d->cursor_commit,&d->cursor_rollback};
        for(unsigned i=0;i<2;++i){
            SQLUSMALLINT value=SQL_CB_PRESERVE;
            if(SQL_SUCCEEDED(get(d->raw,which[i],&value,sizeof(value),NULL)) && value<=SQL_CB_PRESERVE)*behavior[i]=value;
        }
    }
}
static ClientCursor *client_cursor(DmHandle *s){
    if(!s->cursor){
        ClientCursor *c=allocate(sizeof(*c));if(!c)return NULL;
        c->array_size=1;c->type=SQL_CURSOR_FORWARD_ONLY;c->retrieve=SQL_RD_ON;
        for(ConnectionSetting *p=s->parent->settings;p;p=p->next){
            switch(p->def.id){
            case SQL_ROWSET_SIZE:if(p->number && p->number<=INTPTR_MAX)c->array_size=p->number;break;
            case SQL_BIND_TYPE:c->bind_type=p->number;break;
            case SQL_CURSOR_TYPE:c->type=p->number==SQL_CURSOR_FORWARD_ONLY?SQL_CURSOR_FORWARD_ONLY:SQL_CURSOR_STATIC;break;
            case SQL_USE_BOOKMARKS:c->bookmarks=p->number;break;
            case SQL_RETRIEVE_DATA:c->retrieve=p->number;break;
            }
        }
        s->cursor=c;
    }
    return s->cursor;
}
static void close_cursor_reader(DmHandle *s){
    ClientCursor *c=s->cursor;if(!c)return;
    if(c->reader)free_driver_child(s->binding,SQL_HANDLE_STMT,c->reader);
    c->reader=NULL;c->reader_row=0;c->reader_phase=reader_idle;free_text(&c->reader_text);c->reader_text=(DriverText){0};
    release(c->reader_args);c->reader_args=NULL;
}
static void reset_cursor_rows(DmHandle *s){
    ClientCursor *c=s->cursor;if(!c)return;
    if(c->file)CloseHandle(c->file);
    while(c->problems){
        CursorProblem *p=c->problems;c->problems=p->next;clear_driver_diagnostics(&p->records);release(p);
    }
    clear_driver_diagnostics(&c->failed_fetch);
    release(c->memory);release(c->row);c->file=NULL;c->memory=c->row=NULL;
    c->capacity=c->stride=0;c->count=c->start=c->used=c->selected=0;
    c->eof=c->staged=c->raw_closed=FALSE;c->fetch_api=stmt_idle;
}
static BOOL cursor_closed_underlying(DmHandle *s){return s->cursor && s->cursor->raw_closed;}
static void complete_cursor_transaction(DmHandle *d,SQLSMALLINT action){
    if(!d->client_cursors)return;
    SQLUSMALLINT behavior=action==SQL_COMMIT?d->cursor_commit:d->cursor_rollback;
    if(behavior==SQL_CB_PRESERVE)return;
    /* 連線在交易完成前持續 busy。鎖內取出同連線的敘述，鎖外才呼叫驅動釋放重讀游標。 */
    DmHandle *list=NULL;
    AcquireSRWLockShared(&handles_lock);
    for(DmHandle *s=handles;s;s=s->next)if(s->parent==d && s->cursor){
        s->cursor->transaction_next=list;list=s;
    }
    ReleaseSRWLockShared(&handles_lock);
    while(list){
        DmHandle *s=list;ClientCursor *c=s->cursor;list=c->transaction_next;c->transaction_next=NULL;
        close_cursor_reader(s);reset_cursor_rows(s);clear_fetch_mode(s);s->executed=FALSE;
        if(behavior==SQL_CB_DELETE){release(c->query);c->query=NULL;c->select_query=FALSE;}
    }
}
static void free_cursor_column(CursorColumn *b){if(b){release(b->scratch);release(b);}}
static void unbind_cursor(DmHandle *s){
    ClientCursor *c=s->cursor;if(!c)return;
    for(CursorColumn **slot=&c->columns;*slot;){
        CursorColumn *b=*slot;
        if(c->count || c->staged){
            /* 已讀列的欄寬在此結果集內固定，保留舊快取的欄位位置。 */
            b->app=NULL;b->app_indicator=NULL;slot=&b->next;
        }else{*slot=b->next;free_cursor_column(b);}
    }
}
static BOOL cursor_unbind_live(DmHandle *s){
    if(!s->cursor || (!s->cursor->count && !s->cursor->staged))return FALSE;
    unbind_cursor(s);return TRUE;
}
static void dispose_cursor(DmHandle *s){
    ClientCursor *c=s->cursor;if(!c)return;
    reset_cursor_rows(s);unbind_cursor(s);release(c->query);release(c->candidate);
    /* SQLDisconnect／程序結束已由驅動收回原始敘述，不能再次呼叫。 */
    free_text(&c->reader_text);release(c->reader_args);release(c);s->cursor=NULL;
}
static SQLSMALLINT cursor_default_type(DmHandle *s,SQLUSMALLINT index){
    BOOL wide=s->binding->unicode;SQLSMALLINT type=0;
    __typeof__(&SQLDescribeCol) desc=(__typeof__(&SQLDescribeCol))(uintptr_t)
        text_proc(s->binding->library,&wide,"SQLDescribeCol","SQLDescribeColA","SQLDescribeColW");
    if(!desc || !SQL_SUCCEEDED(desc(s->raw,index,NULL,0,NULL,&type,NULL,NULL,NULL)))return 0;
    switch(type){
    case SQL_CHAR:case SQL_VARCHAR:case SQL_LONGVARCHAR:case SQL_DECIMAL:case SQL_NUMERIC:return SQL_C_CHAR;
    case SQL_WCHAR:case SQL_WVARCHAR:case SQL_WLONGVARCHAR:return SQL_C_WCHAR;
    case SQL_BINARY:case SQL_VARBINARY:case SQL_LONGVARBINARY:return SQL_C_BINARY;
    case SQL_TINYINT:return SQL_C_UTINYINT;
    case SQL_SMALLINT:return SQL_C_SHORT;
    case SQL_INTEGER:return SQL_C_LONG;
    case SQL_BIGINT:return SQL_C_SBIGINT;
    case SQL_REAL:return SQL_C_FLOAT;
    case SQL_FLOAT:case SQL_DOUBLE:return SQL_C_DOUBLE;
    default:return type;
    }
}
static SIZE_T cursor_width(SQLSMALLINT type,SQLLEN cap){
    switch(type){
    case SQL_C_CHAR:case SQL_C_BINARY:case SQL_C_WCHAR:return (SIZE_T)cap;
    case SQL_C_BIT:case SQL_C_TINYINT:case SQL_C_STINYINT:case SQL_C_UTINYINT:return 1;
    case SQL_C_SHORT:case SQL_C_SSHORT:case SQL_C_USHORT:return 2;
    case SQL_C_LONG:case SQL_C_SLONG:case SQL_C_ULONG:case SQL_C_FLOAT:return 4;
    case SQL_C_SBIGINT:case SQL_C_UBIGINT:case SQL_C_DOUBLE:return 8;
    case SQL_C_DATE:case SQL_C_TYPE_DATE:return sizeof(SQL_DATE_STRUCT);
    case SQL_C_TIME:case SQL_C_TYPE_TIME:return sizeof(SQL_TIME_STRUCT);
    case SQL_C_TIMESTAMP:case SQL_C_TYPE_TIMESTAMP:return sizeof(SQL_TIMESTAMP_STRUCT);
    case SQL_C_GUID:return sizeof(SQLGUID);
    case SQL_C_NUMERIC:return sizeof(SQL_NUMERIC_STRUCT);
    default:return type>=SQL_C_INTERVAL_YEAR && type<=SQL_C_INTERVAL_MINUTE_TO_SECOND?sizeof(SQL_INTERVAL_STRUCT):SIZE_MAX;
    }
}
static SQLRETURN cursor_bind(DmHandle *s,SQLUSMALLINT index,SQLSMALLINT type,void *app,SQLLEN cap,SQLLEN *ind){
    ClientCursor *c=client_cursor(s);if(!c)return finish_statement(s,SQL_ERROR,&no_memory,FALSE);
    CursorColumn **slot=&c->columns;while(*slot && (*slot)->index<index)slot=&(*slot)->next;
    CursorColumn *old=*slot && (*slot)->index==index?*slot:NULL;
    if(cap<0)return finish_statement(s,SQL_ERROR,&bad_length,FALSE);
    BOOL omit=!app && !ind;
    if(!index && !omit){
        if(!c->bookmarks)return finish_statement(s,SQL_ERROR,&cursor_column_index,FALSE);
        if(type!=SQL_C_VARBOOKMARK && type!=SQL_C_BOOKMARK)return finish_statement(s,SQL_ERROR,&cursor_column_type,FALSE);
        if(!s->binding->modern && cap!=4)return finish_statement(s,SQL_ERROR,&bad_length,FALSE);
    }
    if(old && ((old->type==type && old->capacity==cap) || (omit && (c->count || c->staged)))){
        old->app=app;old->app_indicator=ind;
        return finish_statement(s,SQL_SUCCESS,NULL,FALSE);
    }
    if(c->count || c->staged)return finish_statement(s,SQL_ERROR,&sequence,FALSE);
    SQLSMALLINT storage_type=type;
    if(type==SQL_C_DEFAULT && !omit && s->executed)storage_type=cursor_default_type(s,index);
    if(type==SQL_C_DEFAULT && !storage_type)storage_type=SQL_C_DEFAULT;
    SIZE_T width=cursor_width(storage_type,cap);
    if(storage_type==SQL_C_DEFAULT)width=(SIZE_T)cap>sizeof(SQL_INTERVAL_STRUCT)?(SIZE_T)cap:sizeof(SQL_INTERVAL_STRUCT);
    if(!index && type==SQL_C_BOOKMARK && !s->binding->modern)width=4;
    if(!omit && width==SIZE_MAX)return finish_statement(s,SQL_ERROR,&cursor_column_type,FALSE);
    CursorColumn *b=NULL;
    if(!omit){
        b=allocate(sizeof(*b));if(!b)return finish_statement(s,SQL_ERROR,&no_memory,FALSE);
        *b=(CursorColumn){.index=index,.type=type,.storage_type=storage_type,.width=width,.capacity=cap,.app=app,.app_indicator=ind};
        SIZE_T room=type==SQL_C_DEFAULT?(SIZE_T)cap:width;
        if(type==SQL_C_DEFAULT && room<sizeof(SQL_INTERVAL_STRUCT))room=sizeof(SQL_INTERVAL_STRUCT);
        if(index && !(b->scratch=allocate(room?room:1))){release(b);return finish_statement(s,SQL_ERROR,&no_memory,FALSE);}
    }
    SQLRETURN rc=SQL_SUCCESS;
    if(index){
        __typeof__(&SQLBindCol) bind=DM_PROC(s->binding->library,"SQLBindCol",__typeof__(&SQLBindCol));
        if(!bind){free_cursor_column(b);return finish_statement(s,SQL_ERROR,&no_function,FALSE);}
        rc=bind(s->raw,index,type,b?b->scratch:NULL,cap,b?&b->indicator:NULL);
    }
    if(SQL_SUCCEEDED(rc)){
        CursorColumn *next=old?old->next:*slot;if(b)b->next=next;*slot=b?b:next;free_cursor_column(old);
        release(c->row);c->row=NULL;c->stride=0;
    }else free_cursor_column(b);
    return finish_statement(s,rc,NULL,FALSE);
}
static const DmError *prepare_cursor_row(DmHandle *s){
    ClientCursor *c=s->cursor;
    if(c->row)return NULL;
    SIZE_T stride=sizeof(SQLUSMALLINT);
    for(CursorColumn *b=c->columns;b;b=b->next)if(b->index){
        if(b->type==SQL_C_DEFAULT){
            SQLSMALLINT t=cursor_default_type(s,b->index);
            SIZE_T width=cursor_width(t,b->capacity);
            if(width==SIZE_MAX)return &cursor_column_type;
            /* 同一個 SQL_C_DEFAULT 綁定可供下一次執行不同型別的結果集使用。 */
            SIZE_T room=(SIZE_T)b->capacity>sizeof(SQL_INTERVAL_STRUCT)?(SIZE_T)b->capacity:sizeof(SQL_INTERVAL_STRUCT);
            if(width>room)return &bad_length;
            b->storage_type=t;b->width=width;
        }
        if(stride>SIZE_MAX-sizeof(SQLLEN) || b->width>SIZE_MAX-stride-sizeof(SQLLEN))return &no_memory;
        b->offset=stride;stride+=sizeof(SQLLEN)+b->width;
    }
    c->stride=stride;c->row=allocate(stride);return c->row?NULL:&no_memory;
}
/* 列記錄不含客體位址。超過記憶體預算時移往沙箱內的暫存檔，關閉時刪除。 */
static BOOL transfer_cache(HANDLE file,BOOL write,uint64_t pos,BYTE *data,SIZE_T size){
    LARGE_INTEGER seek;seek.QuadPart=(LONGLONG)pos;
    if(pos>INT64_MAX || !SetFilePointerEx(file,seek,NULL,FILE_BEGIN))return FALSE;
    while(size){
        DWORD part=size>0x100000?0x100000:(DWORD)size,done=0;
        if(!(write?WriteFile(file,data,part,&done,NULL):ReadFile(file,data,part,&done,NULL)) || !done)return FALSE;
        size-=done;data+=done;
    }
    return TRUE;
}
static BOOL spill_cursor(ClientCursor *c){
    WCHAR path[MAX_PATH],name[MAX_PATH];
    DWORD n=GetTempPathW(MAX_PATH,path);
    if(!n || n>=MAX_PATH || !GetTempFileNameW(path,L"AJC",0,name))return FALSE;
    HANDLE file=CreateFileW(name,GENERIC_READ|GENERIC_WRITE|DELETE,0,NULL,OPEN_EXISTING,
                            FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE,NULL);
    if(file==INVALID_HANDLE_VALUE){DeleteFileW(name);return FALSE;}
    if(!transfer_cache(file,TRUE,0,c->memory,(SIZE_T)c->count*c->stride)){CloseHandle(file);return FALSE;}
    c->file=file;release(c->memory);c->memory=NULL;c->capacity=0;return TRUE;
}
static const DmError *append_cursor_row(ClientCursor *c){
    if(c->count>=INTPTR_MAX-1 || (uint64_t)c->count+1>(uint64_t)INT64_MAX/c->stride)return &no_memory;
    uint64_t pos=(uint64_t)c->count*c->stride;
    if(!c->file && pos+c->stride>1024*1024 && !spill_cursor(c))return &cursor_io;
    if(c->file){
        if(!transfer_cache(c->file,TRUE,pos,c->row,c->stride))return &cursor_io;
    }else{
        SIZE_T required=(SIZE_T)pos+c->stride;
        if(required>c->capacity){
            SIZE_T size=c->capacity?c->capacity*2:c->stride;
            BYTE *memory=resize_items(c->memory,size,1);if(!memory)return &no_memory;
            c->memory=memory;c->capacity=size;
        }
        cursor_copy(c->memory+(SIZE_T)pos,c->row,c->stride);
    }
    ++c->count;c->staged=FALSE;return NULL;
}
static BYTE *read_cursor_row(ClientCursor *c,SQLLEN number){
    if(number<1 || number>c->count)return NULL;
    uint64_t pos=(uint64_t)(number-1)*c->stride;
    if(!c->file)return c->memory+(SIZE_T)pos;
    return transfer_cache(c->file,FALSE,pos,c->row,c->stride)?c->row:NULL;
}
static BOOL cursor_fetch_problem(DmHandle *s,SQLRETURN rc,const DmError **error){
    ClientCursor *c=s->cursor;DriverDiagnostics records={0};
    collect_driver_diagnostics(s->binding,SQL_HANDLE_STMT,s->raw,s->parent->raw,&records);
    BOOL per_row=SQL_SUCCEEDED(rc);
    for(int i=0;i<records.count;++i){
        WCHAR *state=records.rows[i].state;
        if((state[0]=='2' && state[1]=='2') || (state[0]=='0' && state[1]=='7'))per_row=TRUE;
    }
    if(!per_row){clear_driver_diagnostics(&c->failed_fetch);c->failed_fetch=records;return FALSE;}
    CursorProblem *p=allocate(sizeof(*p));
    if(!p){clear_driver_diagnostics(&records);*error=&no_memory;return FALSE;}
    BOOL wide=s->binding->unicode;
    __typeof__(&SQLGetDiagField) field=(__typeof__(&SQLGetDiagField))(uintptr_t)
        text_proc(s->binding->library,&wide,"SQLGetDiagField","SQLGetDiagFieldA","SQLGetDiagFieldW");
    for(int i=0;i<records.count;++i){
        DriverRecord *r=records.rows+i;
        if(field)field(SQL_HANDLE_STMT,s->raw,(SQLSMALLINT)(i+1),SQL_DIAG_COLUMN_NUMBER,&r->column,0,NULL);
    }
    p->row=c->count+1;p->records=records;p->next=c->problems;c->problems=p;return TRUE;
}
static SQLRETURN finish_cursor_fetch(DmHandle *s,SQLRETURN rc,const DmError *error){
    DriverDiagnostics *failed=&s->cursor->failed_fetch;
    if(!failed->count)return finish_statement(s,rc,error,FALSE);
    DriverDiagnostics records=*failed;*failed=(DriverDiagnostics){0};
    return finish_statement_records(s,rc,error,FALSE,&records);
}
static SQLRETURN fill_cursor(DmHandle *s,SQLLEN through,const DmError **error){
    ClientCursor *c=s->cursor;
    *error=prepare_cursor_row(s);if(*error)return SQL_ERROR;
    OneHandleFn fetch=DM_PROC(s->binding->library,"SQLFetch",OneHandleFn);
    if(!fetch){*error=&no_function;return SQL_ERROR;}
    while(!c->eof && c->count<through){
        if(!c->staged){
            SQLRETURN rc=fetch(s->raw);
            if(rc==SQL_NO_DATA){c->eof=TRUE;break;}
            if(rc!=SQL_SUCCESS){
                if(!warning_or_error(rc))return rc;
                if(!cursor_fetch_problem(s,rc,error))return SQL_ERROR;
            }
            SQLUSMALLINT status=rc==SQL_SUCCESS?SQL_ROW_SUCCESS:rc==SQL_ERROR?SQL_ROW_ERROR:SQL_ROW_SUCCESS_WITH_INFO;
            cursor_copy(c->row,&status,sizeof(status));
            for(CursorColumn *b=c->columns;b;b=b->next)if(b->index){
                cursor_copy(c->row+b->offset,&b->indicator,sizeof(SQLLEN));
                cursor_copy(c->row+b->offset+sizeof(SQLLEN),b->scratch,b->width);
            }
            c->staged=TRUE;
        }
        *error=append_cursor_row(c);if(*error)return SQL_ERROR;
    }
    return SQL_SUCCESS;
}
static SIZE_T cursor_bytes(const CursorColumn *b,SQLLEN n,const BYTE *p){
    if(n==SQL_NULL_DATA)return 0;
    SIZE_T unit=b->storage_type==SQL_C_CHAR?1:b->storage_type==SQL_C_WCHAR?2:0;
    if(!unit && b->storage_type!=SQL_C_BINARY)return b->width;
    if(n>=0){
        SIZE_T available=(SIZE_T)n+unit,limit=b->width;
        if(unit==2)limit&=~(SIZE_T)1;
        return available<limit?available:limit;
    }
    if(!unit)return b->width;
    SIZE_T i=0;while(i+unit<=b->width){BOOL zero=!p[i] && (unit==1 || !p[i+1]);i+=unit;if(zero)break;}
    return i;
}
static void *cursor_address(void *p,SQLULEN offset,SQLULEN index,SIZE_T stride){
    if(!p)return NULL;
    uintptr_t base=(uintptr_t)p;
    if(offset>UINTPTR_MAX-base || (index && stride>(UINTPTR_MAX-base-offset)/index))return NULL;
    return (void*)(base+offset+index*stride);
}
static const DmError *return_cursor_row(ClientCursor *c,const BYTE *row,SQLLEN number,SQLULEN index,SQLULEN offset,BOOL plain){
    const DmError *warning=NULL;
    for(CursorColumn *b=c->columns;b;b=b->next){
        if((b->index && c->retrieve==SQL_RD_OFF) || (!b->index && plain) || (!b->app && !b->app_indicator))continue;
        SQLLEN indicator;SIZE_T bytes;const BYTE *data;
        SQLULEN bookmark=(SQLULEN)number;
        if(!b->index){
            if(bookmark>UINT32_MAX && b->type==SQL_C_VARBOOKMARK)return &cursor_bookmark;
            data=(const BYTE*)&bookmark;indicator=b->type==SQL_C_BOOKMARK?(SQLLEN)b->width:4;
            bytes=b->width<(SIZE_T)indicator?b->width:(SIZE_T)indicator;
            if(b->app && bytes<(SIZE_T)indicator)warning=&truncated;
        }else{
            cursor_copy(&indicator,row+b->offset,sizeof(indicator));data=row+b->offset+sizeof(indicator);
            bytes=cursor_bytes(b,indicator,data);
        }
        void *target=cursor_address(b->app,offset,index,c->bind_type?c->bind_type:b->width);
        void *out_len=cursor_address(b->app_indicator,offset,index,c->bind_type?c->bind_type:sizeof(SQLLEN));
        if((b->app && !target) || (b->app_indicator && !out_len))return &invalid_value;
        if(out_len)cursor_copy(out_len,&indicator,sizeof(indicator));
        if(target && bytes)cursor_copy(target,data,bytes);
    }
    return warning;
}
static SQLLEN cursor_add(SQLLEN value,SQLLEN delta){
    if(delta>0 && value>INTPTR_MAX-delta)return INTPTR_MAX;
    if(delta<0 && value<INTPTR_MIN-delta)return INTPTR_MIN;
    return value+delta;
}
static const DmError cursor_before={L"01S06",L"01S06",L"[AppleJuice][ODBC Cursor Library] Fetch before start returned the first rowset"};
static SQLLEN cursor_start(ClientCursor *c,SQLSMALLINT dir,SQLLEN offset,SQLLEN size,const DmError **warning){
    SQLLEN current=c->start,after=c->count+1;
    switch(dir){
    case SQL_FETCH_FIRST:return 1;
    case SQL_FETCH_LAST:return c->count<size?1:c->count-size+1;
    case SQL_FETCH_NEXT:return current?cursor_add(current,c->used):1;
    case SQL_FETCH_PRIOR:
        if(current<=1)return 0;
        if(current>size)return current-size;
        *warning=&cursor_before;return 1;
    case SQL_FETCH_BOOKMARK:return offset;
    case SQL_FETCH_RELATIVE:
        if((!current && offset>0) || (c->eof && current==after && offset<0))break;
        if(!current || (c->eof && current==after))return current;
        if(current==1 && offset<0)return 0;
        if(cursor_add(current,offset)>0)return cursor_add(current,offset);
        if(offset < -size)return 0;
        *warning=&cursor_before;return 1;
    }
    if(offset>=0)return offset;
    if(offset >= -c->count)return after+offset;
    if(offset < -size)return 0;
    *warning=&cursor_before;return 1;
}
static SQLRETURN cursor_fetch(DmHandle *s,SQLSMALLINT dir,SQLLEN pos,SQLULEN *count,SQLUSMALLINT *status,BOOL extended){
    if(!s->executed)return finish_statement(s,SQL_ERROR,&no_positioned_row,FALSE);
    ClientCursor *c=client_cursor(s);if(!c)return finish_statement(s,SQL_ERROR,&no_memory,FALSE);
    BOOL plain=s->active_op==stmt_fetch;
    if(c->fetch_api && c->fetch_api!=s->active_op)return finish_statement(s,SQL_ERROR,&sequence,FALSE);
    if(!fetch_direction(dir) || (c->type==SQL_CURSOR_FORWARD_ONLY && dir!=SQL_FETCH_NEXT))
        return finish_statement(s,SQL_ERROR,&invalid_fetch,FALSE);
    if(dir==SQL_FETCH_BOOKMARK){
        if(!c->bookmarks || (!extended && !s->fetch_bookmark))return finish_statement(s,SQL_ERROR,&cursor_bookmark,FALSE);
        if(!extended){
            SQLULEN mark=0;cursor_copy(&mark,s->fetch_bookmark,c->bookmarks==SQL_UB_VARIABLE?4:sizeof(mark));
            if(!mark || mark>(SQLULEN)c->count)return finish_statement(s,SQL_ERROR,&cursor_bookmark,FALSE);
            pos=cursor_add((SQLLEN)mark,pos);
        }else if(pos<=0 || pos>c->count)return finish_statement(s,SQL_ERROR,&cursor_bookmark,FALSE);
    }
    SQLLEN size=plain && !s->binding->modern?1:(SQLLEN)c->array_size;
    const DmError *error=NULL,*warning=NULL;SQLRETURN rc=SQL_SUCCESS;
    if(dir==SQL_FETCH_LAST || (dir==SQL_FETCH_ABSOLUTE && pos<0)){
        rc=fill_cursor(s,INTPTR_MAX,&error);if(!SQL_SUCCEEDED(rc))return finish_cursor_fetch(s,rc,error);
    }
    SQLLEN start=cursor_start(c,dir,pos,size,&warning);
    if(start>0){
        rc=fill_cursor(s,cursor_add(start,size-1),&error);
        if(!SQL_SUCCEEDED(rc))return finish_cursor_fetch(s,rc,error);
    }
    close_cursor_reader(s);
    c->fetch_api=s->active_op;c->used=0;c->selected=0;
    c->start=start<=0?0:start>c->count?c->count+1:start;
    if(start>0 && start<=c->count){
        c->used=c->count-start+1;if(c->used>size)c->used=size;c->selected=start;
    }
    if(!extended){count=s->rows_fetched;status=s->row_status;}
    if(count)*count=(SQLULEN)c->used;
    s->legacy_row_count=(SQLULEN)c->used;s->legacy_single_fetch=FALSE;
    SQLULEN offset=c->bind_offset && !(plain && !s->binding->modern)?*c->bind_offset:0;
    SQLLEN failures=0;
    for(SQLLEN i=0;i<c->used;++i){
        BYTE *row=read_cursor_row(c,start+i);if(!row)return finish_statement(s,SQL_ERROR,&cursor_io,FALSE);
        SQLUSMALLINT state;cursor_copy(&state,row,sizeof(state));
        error=state==SQL_ROW_ERROR?NULL:return_cursor_row(c,row,start+i,(SQLULEN)i,offset,plain);
        if(error && error!=&truncated)return finish_statement(s,SQL_ERROR,error,FALSE);
        if(error){state=SQL_ROW_SUCCESS_WITH_INFO;warning=error;}
        if(status)status[i]=state;
        if(state==SQL_ROW_SUCCESS_WITH_INFO)rc=SQL_SUCCESS_WITH_INFO;
        if(state==SQL_ROW_ERROR)++failures;
    }
    if(status)for(SQLLEN i=c->used;i<size;++i)status[i]=SQL_ROW_NOROW;
    if(!c->used)return finish_statement(s,SQL_NO_DATA,NULL,FALSE);
    DriverDiagnostics diags={0};
    if(c->problems){
        for(SQLLEN i=0;i<c->used;++i)for(CursorProblem *p=c->problems;p;p=p->next)if(p->row==start+i){
            int prev=diags.count;
            if(!copy_diagnostics(&diags,&p->records)){clear_driver_diagnostics(&diags);return finish_statement(s,SQL_ERROR,&no_memory,FALSE);}
            for(int j=prev;j<diags.count;++j)diags.rows[j].row=i+1;
            break;
        }
    }
    rc=failures==c->used?SQL_ERROR:warning || failures || rc==SQL_SUCCESS_WITH_INFO?SQL_SUCCESS_WITH_INFO:SQL_SUCCESS;
    return finish_statement_records(s,rc,warning,FALSE,&diags);
}
static SQLRETURN cursor_position(DmHandle *s,SQLSETPOSIROW row,SQLUSMALLINT op,SQLUSMALLINT lock){
    ClientCursor *c=s->cursor;
    if(op!=SQL_POSITION || lock!=SQL_LOCK_NO_CHANGE)return finish_statement(s,SQL_ERROR,&optional_feature,FALSE);
    if(!c || !row || row>(SQLULEN)c->used)return finish_statement(s,SQL_ERROR,&invalid_position,FALSE);
    if(c->fetch_api==stmt_fetch){
        __typeof__(&SQLSetPos) set=DM_PROC(s->binding->library,"SQLSetPos",__typeof__(&SQLSetPos));
        return finish_statement(s,set?set(s->raw,row,op,lock):SQL_ERROR,set?NULL:&optional_feature,FALSE);
    }
    close_cursor_reader(s);c->selected=c->start+(SQLLEN)(row-1);
    return finish_statement(s,SQL_SUCCESS,NULL,FALSE);
}
static BOOL cursor_attribute(DmHandle *s,BOOL set,SQLINTEGER attr,void *value,SQLINTEGER *size,SQLRETURN *result){
    uintptr_t v=(uintptr_t)value,out=0;
    const DmError *error=NULL;
    ClientCursor *c=client_cursor(s);if(!c){*result=finish_statement(s,SQL_ERROR,&no_memory,FALSE);return TRUE;}
    switch(attr){
    case SQL_ROWSET_SIZE:case SQL_ATTR_ROW_ARRAY_SIZE:
        if(set){if(!v || v>INTPTR_MAX)error=&invalid_value;else c->array_size=v;}out=c->array_size;break;
    case SQL_ATTR_ROW_BIND_TYPE:
        if(set){if(c->fetch_api && c->bind_type!=v)error=&attr_now;else c->bind_type=v;}out=c->bind_type;break;
    case SQL_ATTR_ROW_BIND_OFFSET_PTR:if(set)c->bind_offset=value;out=(uintptr_t)c->bind_offset;break;
    case SQL_ATTR_ROWS_FETCHED_PTR:if(set)s->rows_fetched=value;out=(uintptr_t)s->rows_fetched;break;
    case SQL_ATTR_ROW_STATUS_PTR:if(set)s->row_status=value;out=(uintptr_t)s->row_status;break;
    case SQL_ATTR_FETCH_BOOKMARK_PTR:if(set)s->fetch_bookmark=value;out=(uintptr_t)s->fetch_bookmark;break;
    case SQL_ATTR_RETRIEVE_DATA:
        if(set){if(v>SQL_RD_ON)error=&invalid_value;else c->retrieve=v;}out=c->retrieve;break;
    case SQL_ATTR_USE_BOOKMARKS:
        if(set){if(s->executed)error=&attr_now;else if(v>SQL_UB_VARIABLE)error=&invalid_value;else c->bookmarks=v;}out=c->bookmarks;break;
    case SQL_ATTR_CURSOR_TYPE:case SQL_ATTR_CURSOR_SCROLLABLE:
        if(set){
            if(s->executed)error=&attr_now;
            else if(attr==SQL_ATTR_CURSOR_SCROLLABLE){
                if(v!=SQL_NONSCROLLABLE && v!=SQL_SCROLLABLE)error=&invalid_value;
                else c->type=v==SQL_SCROLLABLE?SQL_CURSOR_STATIC:SQL_CURSOR_FORWARD_ONLY;
            }else if(v>SQL_CURSOR_STATIC)error=&invalid_value;
            else if(v==SQL_CURSOR_STATIC || v==SQL_CURSOR_FORWARD_ONLY)c->type=v;
            else{c->type=SQL_CURSOR_STATIC;error=&cursor_change;}
        }
        out=attr==SQL_ATTR_CURSOR_TYPE?c->type:c->type==SQL_CURSOR_STATIC?SQL_SCROLLABLE:SQL_NONSCROLLABLE;break;
    case SQL_ATTR_CURSOR_SENSITIVITY:out=c->type==SQL_CURSOR_STATIC?SQL_INSENSITIVE:SQL_UNSPECIFIED;
        if(set && v!=out)error=v>SQL_SENSITIVE?&invalid_value:&cursor_change;
        break;
    case SQL_ATTR_CONCURRENCY:out=SQL_CONCUR_READ_ONLY;
        if(set && v!=out)error=concurrency_flag((SQLUSMALLINT)v) && v<=UINT16_MAX?&cursor_change:&invalid_value;
        break;
    case SQL_ATTR_SIMULATE_CURSOR:out=SQL_SC_NON_UNIQUE;
        if(set && v!=out)error=v>SQL_SC_UNIQUE?&invalid_value:&cursor_change;
        break;
    case SQL_ATTR_ROW_NUMBER:if(set || !c->selected)error=set?&invalid_option:&no_positioned_row;out=(uintptr_t)c->selected;break;
    default:return FALSE;
    }
    if(!set && !error){if(value)cursor_copy(value,&out,sizeof(out));if(size)*size=sizeof(out);}
    *result=finish_statement(s,error==&cursor_change?SQL_SUCCESS_WITH_INFO:error?SQL_ERROR:SQL_SUCCESS,error,FALSE);
    return TRUE;
}
static SQLRETURN cursor_scroll_options(DmHandle *s,SQLUSMALLINT concurrency,SQLLEN keyset,SQLUSMALLINT rows){
    ScrollCursor type;if(!scroll_cursor(keyset,rows,&type))return finish_statement(s,SQL_ERROR,&row_range,FALSE);
    if(!concurrency_flag(concurrency))return finish_statement(s,SQL_ERROR,&concurrency_range,FALSE);
    if(s->executed)return finish_statement(s,SQL_ERROR,&attr_now,FALSE);
    if(concurrency!=SQL_CONCUR_READ_ONLY || (type.type!=SQL_CURSOR_FORWARD_ONLY && type.type!=SQL_CURSOR_STATIC))
        return finish_statement(s,SQL_ERROR,&optional_feature,FALSE);
    ClientCursor *c=client_cursor(s);if(!c)return finish_statement(s,SQL_ERROR,&no_memory,FALSE);
    c->array_size=rows;c->type=type.type;return finish_statement(s,SQL_SUCCESS,NULL,FALSE);
}
static BOOL cursor_info(SQLUSMALLINT type,SQLUINTEGER *v){
    switch(type){
    case SQL_SCROLL_OPTIONS:*v=SQL_SO_FORWARD_ONLY|SQL_SO_STATIC;break;
    case SQL_BOOKMARK_PERSISTENCE:*v=SQL_BP_SCROLL;break;
    case SQL_FETCH_DIRECTION:*v=SQL_FD_FETCH_NEXT|SQL_FD_FETCH_PRIOR|SQL_FD_FETCH_FIRST|SQL_FD_FETCH_LAST|
                                SQL_FD_FETCH_RELATIVE|SQL_FD_FETCH_ABSOLUTE|SQL_FD_FETCH_BOOKMARK;break;
    case SQL_POS_OPERATIONS:*v=SQL_POS_POSITION;break;
    case SQL_LOCK_TYPES:*v=SQL_LCK_NO_CHANGE;break;
    case SQL_SCROLL_CONCURRENCY:*v=SQL_SCCO_READ_ONLY;break;
    case SQL_STATIC_CURSOR_ATTRIBUTES1:*v=SQL_CA1_NEXT|SQL_CA1_ABSOLUTE|SQL_CA1_RELATIVE|SQL_CA1_BOOKMARK|
                                      SQL_CA1_POS_POSITION|SQL_CA1_LOCK_NO_CHANGE;break;
    case SQL_FORWARD_ONLY_CURSOR_ATTRIBUTES1:*v=SQL_CA1_NEXT;break;
    case SQL_STATIC_CURSOR_ATTRIBUTES2:case SQL_FORWARD_ONLY_CURSOR_ATTRIBUTES2:*v=SQL_CA2_READ_ONLY_CONCURRENCY;break;
    case SQL_DYNAMIC_CURSOR_ATTRIBUTES1:case SQL_DYNAMIC_CURSOR_ATTRIBUTES2:case SQL_KEYSET_CURSOR_ATTRIBUTES1:
    case SQL_KEYSET_CURSOR_ATTRIBUTES2:case SQL_POSITIONED_STATEMENTS:case SQL_STATIC_SENSITIVITY:*v=0;break;
    default:return FALSE;
    }
    return TRUE;
}
#include "guest_odbc_cursor_reader.inc"
