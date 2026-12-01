/* 游標重新定位後，以原查詢的投影及已綁定的欄值重讀資料來源。
   SQL 文字只包含原投影、資料表和引號處理過的欄名。資料值一律透過驅動參數傳遞。 */
typedef struct {const WCHAR *begin,*end;} CursorToken;
static BOOL cursor_letter(WCHAR ch){
    return (ch>='a' && ch<='z') || (ch>='A' && ch<='Z') || ch=='_' || ch>=128;
}
static BOOL cursor_word(WCHAR ch){return cursor_letter(ch) || (ch>='0' && ch<='9') || ch=='$' || ch=='#';}
static CursorToken cursor_token(const WCHAR *p){
    for(;;){
        while(*p && *p<=' ')++p;
        if(p[0]=='-' && p[1]=='-'){while(*p && *p!='\n' && *p!='\r')++p;continue;}
        if(p[0]=='/' && p[1]=='*'){
            p+=2;while(*p && !(p[0]=='*' && p[1]=='/'))++p;
            if(*p)p+=2;
            continue;
        }
        break;
    }
    const WCHAR *start=p;
    if(cursor_word(*p)){while(cursor_word(*p))++p;}
    else if(*p=='\'' || *p=='"' || *p=='[' || *p=='`'){
        WCHAR stop=*p=='['?']':*p;++p;
        while(*p){if(*p++==stop){if(*p!=stop)break;++p;}}
    }else if(*p)++p;
    return (CursorToken){start,p};
}
static BOOL cursor_keyword(CursorToken t,const char *word){
    const WCHAR *p=t.begin;
    for(;p<t.end && *word;++p,++word){
        WCHAR v=*p;if(v>='a' && v<='z')v-=32;if(v!=(BYTE)*word)return FALSE;
    }
    return p==t.end && !*word;
}
typedef struct {const WCHAR *from,*end;BOOL parameter;} CursorSelect;
static BOOL simple_cursor_select(const WCHAR *q,CursorSelect *plan){
    CursorToken first=cursor_token(q);if(!cursor_keyword(first,"SELECT"))return FALSE;
    *plan=(CursorSelect){0};unsigned depth=0;BOOL past_table=FALSE;
    for(CursorToken t=cursor_token(first.end);t.begin!=t.end;t=cursor_token(t.end)){
        WCHAR ch=*t.begin;
        if(ch==';')return !*cursor_token(t.end).begin && !depth;
        if(cursor_keyword(t,"SELECT") || cursor_keyword(t,"JOIN") || cursor_keyword(t,"UNION") ||
           cursor_keyword(t,"GROUP") || cursor_keyword(t,"INTO") || cursor_keyword(t,"INTERSECT") ||
           cursor_keyword(t,"EXCEPT") || cursor_keyword(t,"OUTPUT") || cursor_keyword(t,"FOR"))return FALSE;
        if(ch=='?')plan->parameter=TRUE;
        if(ch=='(')++depth;
        if(ch==')'){if(!depth)return FALSE;--depth;}
        if(!depth && cursor_keyword(t,"FROM")){if(plan->from || plan->parameter)return FALSE;plan->from=t.begin;}
        else if(!depth && plan->from && !past_table){
            if(cursor_keyword(t,"WHERE") || cursor_keyword(t,"ORDER") || cursor_keyword(t,"LIMIT") ||
               cursor_keyword(t,"OFFSET") || cursor_keyword(t,"FETCH") || cursor_keyword(t,"HAVING")){
                plan->end=t.begin;past_table=TRUE;
            }else if(ch==',' || ch=='(' || ch=='?')return FALSE;
        }
        if(!past_table)plan->end=t.end;
    }
    return !depth;
}
static const DmError *remember_cursor_query(DmHandle *s,BOOL wide,const DriverText *text){
    ClientCursor *c=client_cursor(s);if(!c)return &no_memory;
    DriverText utf={0};const DmError *error=convert_driver_text(wide,TRUE,text->data,text->length,INT32_MAX,&utf);
    if(error)return error;
    SIZE_T n=utf.length==SQL_NTS?wide_length(utf.data):(SIZE_T)utf.length;
    WCHAR *q=copy_range(utf.data,n);free_text(&utf);if(!q)return &no_memory;
    release(c->candidate);c->candidate=q;c->has_candidate=TRUE;return NULL;
}
static void finish_cursor_query(DmHandle *s,StatementOp op,SQLRETURN rc){
    ClientCursor *c=s->cursor;
    if((op==stmt_prepare || op==stmt_query) && c->has_candidate &&
       rc!=SQL_STILL_EXECUTING && rc!=SQL_NEED_DATA && rc!=SQL_PARAM_DATA_AVAILABLE){
        if(SQL_SUCCEEDED(rc) || rc==SQL_NO_DATA){
            release(c->query);c->query=c->candidate;c->candidate=NULL;
            c->select_query=cursor_keyword(cursor_token(c->query),"SELECT");
        }
        release(c->candidate);c->candidate=NULL;c->has_candidate=FALSE;
    }else if((op==stmt_more || (op>=stmt_tables && op<=stmt_type_info)) && (SQL_SUCCEEDED(rc) || rc==SQL_NO_DATA)){
        release(c->query);c->query=NULL;c->select_query=FALSE;
    }
}
static BOOL cursor_row_count(DmHandle *s,SQLLEN *count,SQLRETURN *rc){
    ClientCursor *c=s->cursor;if(!s->executed || !c || (!c->fetch_api && !c->select_query))return FALSE;
    if(count)*count=c->fetch_api?c->count:-1;
    *rc=finish_statement(s,SQL_SUCCESS,NULL,FALSE);return TRUE;
}
typedef struct {WCHAR *data;SIZE_T used,capacity;} CursorText;
static BOOL append_cursor_text(CursorText *text,const WCHAR *part,SIZE_T n){
    if(n>INT32_MAX-text->used || text->used+n>=SIZE_MAX/sizeof(WCHAR))return FALSE;
    SIZE_T need=text->used+n+1;
    if(need>text->capacity){
        SIZE_T capacity=need>text->capacity*2?need:text->capacity*2;
        WCHAR *p=resize_items(text->data,capacity,sizeof(WCHAR));if(!p)return FALSE;
        text->data=p;text->capacity=capacity;
    }
    cursor_copy(text->data+text->used,part,n*sizeof(WCHAR));text->used+=n;text->data[text->used]=0;return TRUE;
}
typedef struct {SQLSMALLINT c_type,sql_type,scale;SQLULEN precision;void *data;SQLLEN length,cap;} CursorArgument;
static SQLRETURN describe_cursor_column(DmHandle *s,SQLUSMALLINT index,WCHAR **name,CursorArgument *arg,const DmError **error){
    BOOL wide=s->binding->unicode;
    __typeof__(&SQLDescribeCol) desc=(__typeof__(&SQLDescribeCol))(uintptr_t)
        text_proc(s->binding->library,&wide,"SQLDescribeCol","SQLDescribeColA","SQLDescribeColW");
    if(!desc){*error=&no_function;return SQL_ERROR;}
    SQLSMALLINT n=0;
    SQLRETURN rc=desc(s->raw,index,NULL,0,&n,&arg->sql_type,&arg->precision,&arg->scale,NULL);
    if(!SQL_SUCCEEDED(rc))return rc;
    if(n<=0 || n==INT16_MAX){*error=&invalid_position;return SQL_ERROR;}
    void *raw=allocate(((SIZE_T)n+1)*(wide?2:1));if(!raw){*error=&no_memory;return SQL_ERROR;}
    SQLSMALLINT capacity=n+1;
    rc=desc(s->raw,index,raw,capacity,&n,&arg->sql_type,&arg->precision,&arg->scale,NULL);
    if(SQL_SUCCEEDED(rc) && n>0 && n<capacity){
        DriverText utf={0};*error=convert_driver_text(wide,TRUE,raw,n,INT32_MAX,&utf);
        if(!*error){*name=copy_range(utf.data,(SIZE_T)utf.length);if(!*name)*error=&no_memory;}
        free_text(&utf);
    }else if(SQL_SUCCEEDED(rc))*error=&invalid_position;
    release(raw);return *error?SQL_ERROR:rc;
}
static WCHAR cursor_quote(DmHandle *s){
    BOOL wide=s->binding->unicode;
    __typeof__(&SQLGetInfo) get=(__typeof__(&SQLGetInfo))(uintptr_t)
        text_proc(s->binding->library,&wide,"SQLGetInfo","SQLGetInfoA","SQLGetInfoW");
    WCHAR quote[3]={0};
    if(!get || !SQL_SUCCEEDED(get(s->parent->raw,SQL_IDENTIFIER_QUOTE_CHAR,quote,sizeof(quote),NULL)))return 0;
    WCHAR ch=wide?quote[0]:*(BYTE*)quote;return ch==' '?0:ch;
}
static const DmError *append_cursor_name(CursorText *query,const WCHAR *name,WCHAR quote){
    SIZE_T n=wide_length(name);
    if(!quote){
        if(!cursor_letter(*name))return &invalid_position;
        for(SIZE_T i=1;i<n;++i)if(!cursor_word(name[i]))return &invalid_position;
        return append_cursor_text(query,name,n)?NULL:&no_memory;
    }
    if(!append_cursor_text(query,&quote,1))return &no_memory;
    WCHAR stop=quote=='['?']':quote;
    for(SIZE_T i=0;i<n;++i){
        if(!append_cursor_text(query,name+i,1) || (name[i]==stop && !append_cursor_text(query,&stop,1)))return &no_memory;
    }
    return append_cursor_text(query,&stop,1)?NULL:&no_memory;
}
static const DmError no_search_columns={L"SL010",L"SL010",L"[AppleJuice][ODBC Cursor Library] Unable to identify the current row"};
static SQLRETURN build_cursor_search(DmHandle *s,const CursorSelect *plan,CursorText *query,SQLUSMALLINT *params,const DmError **error){
    ClientCursor *c=s->cursor;SIZE_T binds=0,total=0;
    if(!plan->from){
        if(plan->parameter){*error=&no_search_columns;return SQL_ERROR;}
        if(!append_cursor_text(query,c->query,wide_length(c->query))){*error=&no_memory;return SQL_ERROR;}
        c->reader_remaining=c->selected;return SQL_SUCCESS;
    }
    for(CursorColumn *b=c->columns;b;b=b->next)if(b->index && (b->app || b->app_indicator)){
        if(b->width>SIZE_MAX-total-7){*error=&no_memory;return SQL_ERROR;}
        total+=(b->width+7)&~(SIZE_T)7;++binds;
    }
    if(!binds || !plan->end){*error=&no_search_columns;return SQL_ERROR;}
    if(binds>(SIZE_MAX-total)/sizeof(CursorArgument)){*error=&no_memory;return SQL_ERROR;}
    CursorArgument *args=allocate(binds*sizeof(*args)+total);if(!args){*error=&no_memory;return SQL_ERROR;}
    c->reader_args=args;BYTE *data=(BYTE*)(args+binds),*row=read_cursor_row(c,c->selected);
    if(!row){*error=&cursor_io;return SQL_ERROR;}
    if(!append_cursor_text(query,c->query,(SIZE_T)(plan->end-c->query))){*error=&no_memory;return SQL_ERROR;}
    WCHAR quote=cursor_quote(s);BOOL first=TRUE;
    for(CursorColumn *b=c->columns;b;b=b->next)if(b->index && (b->app || b->app_indicator)){
        CursorArgument *arg=args+*params;WCHAR *name=NULL;
        SQLRETURN rc=describe_cursor_column(s,b->index,&name,arg,error);if(!SQL_SUCCEEDED(rc))return rc;
        if(!append_cursor_text(query,first?L" WHERE ":L" AND ",first?7:5))*error=&no_memory;
        if(!*error)*error=append_cursor_name(query,name,quote);
        release(name);if(*error)return SQL_ERROR;first=FALSE;
        cursor_copy(&arg->length,row+b->offset,sizeof(arg->length));
        BOOL is_null=arg->length==SQL_NULL_DATA;
        if(!append_cursor_text(query,is_null?L" IS NULL":L" = ?",is_null?8:4)){*error=&no_memory;return SQL_ERROR;}
        if(is_null)continue;
        if(arg->length<0 || (SQLULEN)arg->length>b->width ||
           ((b->storage_type==SQL_C_CHAR || b->storage_type==SQL_C_WCHAR) &&
            (SQLULEN)arg->length+(b->storage_type==SQL_C_WCHAR?2:1)>b->width)){*error=&no_search_columns;return SQL_ERROR;}
        arg->c_type=b->type;arg->cap=(SQLLEN)b->width;arg->data=data;
        cursor_copy(data,row+b->offset+sizeof(SQLLEN),b->width);data+=(b->width+7)&~(SIZE_T)7;++*params;
    }
    c->reader_remaining=1;return SQL_SUCCESS;
}
static SQLRETURN start_cursor_reader(DmHandle *s,const DmError **error){
    ClientCursor *c=s->cursor;CursorSelect plan;
    if(!c->query || !simple_cursor_select(c->query,&plan)){*error=&no_search_columns;return SQL_ERROR;}
    HMODULE lib=s->binding->library;BOOL wide=s->binding->unicode;
    __typeof__(&SQLGetInfo) get=(__typeof__(&SQLGetInfo))(uintptr_t)text_proc(lib,&wide,"SQLGetInfo","SQLGetInfoA","SQLGetInfoW");
    SQLUSMALLINT max_active=0;
    BOOL singleton=get && SQL_SUCCEEDED(get(s->parent->raw,SQL_MAX_CONCURRENT_ACTIVITIES,&max_active,sizeof(max_active),NULL)) && max_active==1;
    SQLRETURN rc=SQL_SUCCESS;
    if(singleton && !c->raw_closed){
        rc=fill_cursor(s,INTPTR_MAX,error);if(!SQL_SUCCEEDED(rc))return rc;
    }
    CursorText q={0};SQLUSMALLINT count=0;rc=build_cursor_search(s,&plan,&q,&count,error);
    if(SQL_SUCCEEDED(rc)){
        wide=s->binding->unicode;
        if(!text_proc(lib,&wide,"SQLExecDirect","SQLExecDirectA","SQLExecDirectW"))*error=&no_function;
        else{
            *error=convert_driver_text(TRUE,wide,q.data,(SQLINTEGER)q.used,INT32_MAX,&c->reader_text);
            if(!*error && c->reader_text.data==q.data){c->reader_text.owned=TRUE;q.data=NULL;}
        }
    }
    release(q.data);if(!SQL_SUCCEEDED(rc) || *error)return *error?SQL_ERROR:rc;
    if(singleton && !c->raw_closed){
        __typeof__(&SQLFreeStmt) close=DM_PROC(lib,"SQLFreeStmt",__typeof__(&SQLFreeStmt));
        OneHandleFn close_cursor=DM_PROC(lib,"SQLCloseCursor",OneHandleFn);
        if(!close && !close_cursor){*error=&no_function;return SQL_ERROR;}
        rc=close_cursor?close_cursor(s->raw):close(s->raw,SQL_CLOSE);
        if(!SQL_SUCCEEDED(rc))return rc;
        c->raw_closed=TRUE;
    }
    if(s->binding->modern)rc=DM_PROC(lib,"SQLAllocHandle",AllocHandleFn)(SQL_HANDLE_STMT,s->parent->raw,&c->reader);
    else{
        __typeof__(&SQLAllocStmt) alloc=DM_PROC(lib,"SQLAllocStmt",__typeof__(&SQLAllocStmt));
        if(!alloc){*error=&no_function;return SQL_ERROR;}
        rc=alloc(s->parent->raw,&c->reader);
    }
    if(!SQL_SUCCEEDED(rc))return rc;
    if(!c->reader){*error=&driver_error;return SQL_ERROR;}
    __typeof__(&SQLBindParameter) bind=DM_PROC(lib,"SQLBindParameter",__typeof__(&SQLBindParameter));
    __typeof__(&SQLBindParam) old_bind=DM_PROC(lib,"SQLBindParam",__typeof__(&SQLBindParam));
    if(!old_bind && !bind)old_bind=DM_PROC(lib,"SQLSetParam",__typeof__(&SQLBindParam));
    if(count && !bind && !old_bind){*error=&no_function;return SQL_ERROR;}
    CursorArgument *args=c->reader_args;
    for(unsigned i=0;i<count;++i){
        CursorArgument *a=args+i;
        rc=bind?bind(c->reader,(SQLUSMALLINT)(i+1),SQL_PARAM_INPUT,a->c_type,a->sql_type,a->precision,a->scale,a->data,a->cap,&a->length):
                old_bind(c->reader,(SQLUSMALLINT)(i+1),a->c_type,a->sql_type,a->precision,a->scale,a->data,&a->length);
        if(!SQL_SUCCEEDED(rc))return rc;
    }
    c->reader_row=c->selected;c->reader_phase=reader_execute;return SQL_SUCCESS;
}
static SQLRETURN cursor_data(DmHandle *s,SQLUSMALLINT col,SQLSMALLINT type,void *out,SQLLEN cap,SQLLEN *length){
    ClientCursor *c=s->cursor;
    if(!c || !s->has_fetched_rows || !c->selected)return finish_statement(s,SQL_ERROR,&no_positioned_row,FALSE);
    if(c->type==SQL_CURSOR_FORWARD_ONLY)return finish_statement(s,SQL_ERROR,&invalid_position,FALSE);
    if(cap<0)return finish_statement(s,SQL_ERROR,&bad_length,FALSE);
    if(!col){
        if(!c->bookmarks || (type!=SQL_C_VARBOOKMARK && type!=SQL_C_BOOKMARK))return finish_statement(s,SQL_ERROR,&cursor_column_index,FALSE);
        SQLULEN mark=(SQLULEN)c->selected;SQLLEN width=type==SQL_C_BOOKMARK && s->binding->modern?(SQLLEN)sizeof(mark):4;
        if(type==SQL_C_VARBOOKMARK && mark>UINT32_MAX)return finish_statement(s,SQL_ERROR,&cursor_bookmark,FALSE);
        SQLLEN bytes=type==SQL_C_BOOKMARK || cap>=width?width:cap;
        if(out)cursor_copy(out,&mark,(SIZE_T)bytes);
        if(length)*length=width;
        return finish_statement(s,out && bytes<width?SQL_SUCCESS_WITH_INFO:SQL_SUCCESS,out && bytes<width?&truncated:NULL,FALSE);
    }
    HMODULE lib=s->binding->library;const DmError *error=NULL;SQLRETURN rc=SQL_SUCCESS;
    if(c->reader_phase==reader_idle)rc=start_cursor_reader(s,&error);
    if(SQL_SUCCEEDED(rc) && c->reader_phase==reader_execute){
        BOOL wide=s->binding->unicode;
        __typeof__(&SQLExecDirect) run=(__typeof__(&SQLExecDirect))(uintptr_t)text_proc(lib,&wide,"SQLExecDirect","SQLExecDirectA","SQLExecDirectW");
        rc=run(c->reader,c->reader_text.data,c->reader_text.length);
        if(SQL_SUCCEEDED(rc))c->reader_phase=reader_fetch;
    }
    if(SQL_SUCCEEDED(rc) && c->reader_phase==reader_fetch){
        OneHandleFn fetch=DM_PROC(lib,"SQLFetch",OneHandleFn);
        if(!fetch){rc=SQL_ERROR;error=&no_function;}
        while(SQL_SUCCEEDED(rc) && c->reader_remaining){
            rc=fetch(c->reader);
            if(SQL_SUCCEEDED(rc))--c->reader_remaining;
            if(rc==SQL_NO_DATA){rc=SQL_ERROR;error=&invalid_position;}
        }
        if(SQL_SUCCEEDED(rc))c->reader_phase=reader_ready;
    }
    if(SQL_SUCCEEDED(rc)){
        __typeof__(&SQLGetData) get=DM_PROC(lib,"SQLGetData",__typeof__(&SQLGetData));
        if(get)rc=get(c->reader,col,type,out,cap,length);else{error=&no_function;rc=SQL_ERROR;}
    }
    DriverDiagnostics diags={0};
    if(!error && warning_or_error(rc)){
        collect_driver_diagnostics(s->binding,SQL_HANDLE_STMT,c->reader?c->reader:s->raw,s->parent->raw,&diags);
        if(rc==SQL_ERROR && !diags.count)error=&driver_error;
    }
    if(rc==SQL_ERROR)close_cursor_reader(s);
    return finish_statement_records(s,rc,error,FALSE,&diags);
}
