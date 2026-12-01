/* 綁定保存應用程式位址。ANSI 驅動需要的轉碼在執行時讀取，讓唯讀輸入和延遲修改都生效。 */
typedef struct {
    SQLUSMALLINT index;
    SQLSMALLINT direction,c_type,sql_type,scale;
    SQLULEN column_size;
    void *data;
    SQLLEN capacity,*indicator;
} Parameter;
typedef struct {SQLULEN count,stride,offset;SQLUSMALLINT *operations;} ParameterLayout;
typedef struct {
    BYTE *data,*indicators;
    SQLLEN capacity;
    ParameterLayout layout;
    SQLULEN app_width;
    LONG *shares;
} ParameterBuffers;
typedef struct WideParameter {
    struct WideParameter *next;
    Parameter app;
    ParameterBuffers buffers;
    SQLLEN *octets;
    BOOL separate_lengths;
} WideParameter;
static const DmError parameter_index={L"07009",L"S1002",L"[AppleJuice][ODBC Driver Manager] Invalid parameter number"};
static const DmError parameter_direction={L"HY105",L"S1105",L"[AppleJuice][ODBC Driver Manager] Invalid parameter type"};
static const DmError encoding_error={L"22018",L"22005",L"[AppleJuice][ODBC Driver Manager] Invalid character value"};
static void free_parameter_buffers(ParameterBuffers *b){
    if(!b->shares || !InterlockedDecrement(b->shares)){release(b->data);release(b->indicators);release(b->shares);}
    *b=(ParameterBuffers){0};
}
static void clear_parameter_stream(DmHandle *s){
    free_text(&s->put_text);s->put_text=(DriverText){0};s->put_pending=FALSE;s->pending_surrogate=0;s->stream_param=NULL;
}
static void free_parameter_records(WideParameter *list){
    while(list){WideParameter *p=list;list=p->next;free_parameter_buffers(&p->buffers);release(p);}
}
static void clear_parameters(DmHandle *owner){
    clear_parameter_stream(owner);free_parameter_records(owner->wide_params);owner->wide_params=NULL;
}
static WideParameter **parameter_slot(DmHandle *owner,SQLUSMALLINT index){
    WideParameter **slot=&owner->wide_params;
    while(*slot && (*slot)->app.index!=index)slot=&(*slot)->next;
    return slot;
}
static BOOL parameter_descriptor_field(DmHandle *h,SQLSMALLINT rec,SQLSMALLINT field,void *out,SQLINTEGER *size){
    DmHandle *owner=descriptor_parameters(h);if(!owner || rec<1)return FALSE;
    WideParameter *p=*parameter_slot(owner,(SQLUSMALLINT)rec);if(!p)return FALSE;
    SQLINTEGER n;
    switch(field){
    case SQL_DESC_TYPE:case SQL_DESC_CONCISE_TYPE:n=sizeof(SQLSMALLINT);if(out)*(SQLSMALLINT*)out=SQL_C_WCHAR;break;
    case SQL_DESC_OCTET_LENGTH:n=sizeof(SQLLEN);if(out)*(SQLLEN*)out=p->app.capacity;break;
    case SQL_DESC_DATA_PTR:n=sizeof(void*);if(out)*(void**)out=p->app.data;break;
    case SQL_DESC_OCTET_LENGTH_PTR:n=sizeof(void*);if(out)*(void**)out=p->separate_lengths?p->octets:p->app.indicator;break;
    case SQL_DESC_INDICATOR_PTR:n=sizeof(void*);if(out)*(void**)out=p->app.indicator;break;
    default:return FALSE;
    }
    if(size)*size=n;
    return TRUE;
}
static void forget_parameter_record(DmHandle *h,SQLSMALLINT rec){
    DmHandle *owner=descriptor_parameters(h);if(!owner || rec<1)return;
    WideParameter **slot=parameter_slot(owner,(SQLUSMALLINT)rec),*old=*slot;
    if(old){*slot=old->next;old->next=NULL;free_parameter_records(old);}
}
static void parameter_descriptor_write(DmHandle *h,SQLSMALLINT rec,SQLSMALLINT field,void *value){
    DmHandle *owner=descriptor_parameters(h);if(!owner)return;
    if(field==SQL_DESC_COUNT){
        WideParameter **slot=&owner->wide_params;
        while(*slot){
            WideParameter *p=*slot;
            if(p->app.index<=(uintptr_t)value){slot=&p->next;continue;}
            *slot=p->next;p->next=NULL;free_parameter_records(p);
        }
    }else if(rec>0){
        WideParameter *p=*parameter_slot(owner,(SQLUSMALLINT)rec);if(!p)return;
        if(field==SQL_DESC_DATA_PTR)p->app.data=value;
        else if(field==SQL_DESC_OCTET_LENGTH)p->app.capacity=(SQLLEN)(intptr_t)value;
        else if(field==SQL_DESC_OCTET_LENGTH_PTR){p->octets=value;p->separate_lengths=TRUE;}
        else if(field==SQL_DESC_INDICATOR_PTR){
            if(!p->separate_lengths)p->octets=p->app.indicator;
            p->separate_lengths=TRUE;p->app.indicator=value;
        }
    }
}
static BOOL copy_parameter_records(DmHandle *h,BOOL native,WideParameter **result){
    DmHandle *owner=descriptor_parameters(h);if(!owner)return TRUE;
    for(WideParameter *p=owner->wide_params;p;p=p->next){
        WideParameter *copy=allocate(sizeof(*copy));if(!copy)return FALSE;
        *copy=*p;copy->buffers=(ParameterBuffers){0};
        if(native && p->buffers.indicators){
            if(!p->buffers.shares){
                p->buffers.shares=allocate(sizeof(LONG));
                if(!p->buffers.shares){release(copy);return FALSE;}
                *p->buffers.shares=1;
            }
            InterlockedIncrement(p->buffers.shares);copy->buffers=p->buffers;
        }
        copy->next=*result;*result=copy;
    }
    return TRUE;
}
static SQLRETURN restore_parameter_record(DmHandle *h,SQLSMALLINT rec){
    WideParameter *p=*parameter_slot(descriptor_parameters(h),(SQLUSMALLINT)rec);
    if(!p->buffers.indicators)return SQL_SUCCESS;
    BOOL wide=FALSE;SetDescFieldFn set=desc_set_proc(h,&wide);if(!set)return SQL_ERROR;
    SQLRETURN rc=set(h->raw,rec,SQL_DESC_INDICATOR_PTR,p->app.indicator,0);
    if(SQL_SUCCEEDED(rc))rc=set(h->raw,rec,SQL_DESC_OCTET_LENGTH_PTR,p->separate_lengths?p->octets:p->app.indicator,0);
    if(SQL_SUCCEEDED(rc))rc=set(h->raw,rec,SQL_DESC_OCTET_LENGTH,(void*)(intptr_t)p->app.capacity,0);
    if(SQL_SUCCEEDED(rc))rc=set(h->raw,rec,SQL_DESC_DATA_PTR,p->app.data,0);
    return rc;
}
static void update_parameter_record(DmHandle *h,SQLSMALLINT n,SQLLEN length,void *data,SQLLEN *octets,SQLLEN *indicator){
    WideParameter *p=*parameter_slot(descriptor_parameters(h),(SQLUSMALLINT)n);
    free_parameter_buffers(&p->buffers);p->app.capacity=length;p->app.data=data;
    p->octets=octets;p->app.indicator=indicator;p->separate_lengths=TRUE;
}
static BOOL output_parameter(SQLSMALLINT dir){return dir==SQL_PARAM_OUTPUT || dir==SQL_PARAM_INPUT_OUTPUT;}
static BOOL streamed_parameter(SQLSMALLINT dir){return dir==SQL_PARAM_OUTPUT_STREAM || dir==SQL_PARAM_INPUT_OUTPUT_STREAM;}
static SQLRETURN raw_parameter(DmHandle *s,const Parameter *p,BOOL set_param,const DmError **error){
    HMODULE lib=s->binding->library;
    __typeof__(&SQLBindParameter) bind=DM_PROC(lib,"SQLBindParameter",__typeof__(&SQLBindParameter));
    if(bind)return bind(s->raw,p->index,p->direction,p->c_type,p->sql_type,p->column_size,p->scale,p->data,p->capacity,p->indicator);
    const char *name=p->direction==SQL_PARAM_INPUT?"SQLBindParam":p->direction==SQL_PARAM_INPUT_OUTPUT?"SQLSetParam":NULL;
    __typeof__(&SQLBindParam) old=name?DM_PROC(lib,name,__typeof__(&SQLBindParam)):NULL;
    if(old && (p->direction==SQL_PARAM_INPUT || set_param))
        return old(s->raw,p->index,p->c_type,p->sql_type,p->column_size,p->scale,p->data,p->indicator);
    *error=&no_function;return SQL_ERROR;
}
static SQLRETURN bind_parameter(SQLHSTMT id,Parameter p,BOOL set_param){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_bind,&s);if(rc!=SQL_SUCCESS)return rc;
    const DmError *error=NULL;
    if(!p.index)error=&parameter_index;
    else if(p.direction!=SQL_PARAM_INPUT && !output_parameter(p.direction) && !streamed_parameter(p.direction))error=&parameter_direction;
    else if(p.capacity<0 && !set_param)error=&bad_length;
    else if(!p.data && ((!p.indicator && p.direction!=SQL_PARAM_OUTPUT) ||
            (p.direction==SQL_PARAM_OUTPUT && p.capacity>0 &&
             (p.c_type==SQL_C_CHAR || p.c_type==SQL_C_WCHAR || p.c_type==SQL_C_BINARY))))error=&null_argument;
    else error=driver_sql_type(s,&p.sql_type);
    if(!error && ((p.c_type>=SQL_C_DATE && p.c_type<=SQL_C_TIMESTAMP) ||
                  (p.c_type>=SQL_C_TYPE_DATE && p.c_type<=SQL_C_TYPE_TIMESTAMP)))
        error=driver_sql_type(s,&p.c_type);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    BOOL wide=p.c_type==SQL_C_WCHAR || (p.c_type==SQL_C_DEFAULT &&
                (p.sql_type==SQL_WCHAR || p.sql_type==SQL_WVARCHAR || p.sql_type==SQL_WLONGVARCHAR));
    WideParameter *candidate=NULL;
    if(wide && !s->binding->unicode){
        candidate=allocate(sizeof(*candidate));if(!candidate)return finish_statement(s,SQL_ERROR,&no_memory,FALSE);
        candidate->app=p;p.c_type=SQL_C_CHAR;
    }
    rc=raw_parameter(s,&p,set_param,&error);
    if(SQL_SUCCEEDED(rc)){
        WideParameter **slot=parameter_slot(parameter_owner(s),p.index),*old=*slot;
        if(candidate){candidate->next=old?old->next:NULL;*slot=candidate;}
        else if(old)*slot=old->next;
        if(old){free_parameter_buffers(&old->buffers);release(old);}
    }else release(candidate);
    return finish_statement(s,rc,error,FALSE);
}
SQLRETURN SQL_API aj_SQLBindParameter(SQLHSTMT s,SQLUSMALLINT index,SQLSMALLINT io,SQLSMALLINT c,SQLSMALLINT sql,
        SQLULEN size,SQLSMALLINT scale,SQLPOINTER value,SQLLEN cap,SQLLEN *ind){
    return bind_parameter(s,(Parameter){index,io,c,sql,scale,size,value,cap,ind},FALSE);
}
SQLRETURN SQL_API aj_SQLBindParam(SQLHSTMT s,SQLUSMALLINT index,SQLSMALLINT c,SQLSMALLINT sql,
        SQLULEN size,SQLSMALLINT scale,SQLPOINTER value,SQLLEN *ind){
    return bind_parameter(s,(Parameter){index,SQL_PARAM_INPUT,c,sql,scale,size,value,0,ind},FALSE);
}
SQLRETURN SQL_API aj_SQLSetParam(SQLHSTMT s,SQLUSMALLINT index,SQLSMALLINT c,SQLSMALLINT sql,
        SQLULEN size,SQLSMALLINT scale,SQLPOINTER value,SQLLEN *ind){
    return bind_parameter(s,(Parameter){index,SQL_PARAM_INPUT_OUTPUT,c,sql,scale,size,value,SQL_SETPARAM_VALUE_MAX,ind},TRUE);
}
SQLRETURN SQL_API aj_SQLParamOptions(SQLHSTMT id,SQLULEN count,SQLULEN *processed){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_set_attr,&s);if(rc!=SQL_SUCCESS)return rc;
    if(!count)return finish_statement(s,SQL_ERROR,&row_range,FALSE);
    if(!s->binding->modern)return legacy_param_array(s,count,processed);
    BOOL wide=TRUE;
    __typeof__(&SQLSetStmtAttr) set=(__typeof__(&SQLSetStmtAttr))(uintptr_t)text_proc(s->binding->library,&wide,
                                           "SQLSetStmtAttr","SQLSetStmtAttrA","SQLSetStmtAttrW");
    if(!set)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    DriverDiagnostics diags={0};const DmError *error=NULL;
    rc=set(s->raw,SQL_ATTR_PARAMSET_SIZE,(void*)(uintptr_t)count,0);
    if(warning_or_error(rc))collect_driver_diagnostics(s->binding,SQL_HANDLE_STMT,s->raw,s->parent->raw,&diags);
    if(SQL_SUCCEEDED(rc)){
        BOOL warning=rc==SQL_SUCCESS_WITH_INFO;
        rc=set(s->raw,SQL_ATTR_PARAMS_PROCESSED_PTR,processed,0);
        if(warning_or_error(rc))collect_driver_diagnostics(s->binding,SQL_HANDLE_STMT,s->raw,s->parent->raw,&diags);
        if(rc==SQL_SUCCESS && warning)rc=SQL_SUCCESS_WITH_INFO;
    }
    if(rc==SQL_ERROR && !diags.count)error=&driver_error;
    return finish_statement_records(s,rc,error,FALSE,&diags);
}
static ParameterLayout parameter_layout(DmHandle *s){
    ParameterLayout l={s->legacy_paramset,0,0,NULL};
    if(!s->binding->modern)return l;
    BOOL wide=s->binding->unicode;
    __typeof__(&SQLGetStmtAttr) get=(__typeof__(&SQLGetStmtAttr))(uintptr_t)text_proc(s->binding->library,&wide,
                                          "SQLGetStmtAttr","SQLGetStmtAttrA","SQLGetStmtAttrW");
    if(get){
        SQLULEN *offset=NULL;
        get(s->raw,SQL_ATTR_PARAMSET_SIZE,&l.count,0,NULL);get(s->raw,SQL_ATTR_PARAM_BIND_TYPE,&l.stride,0,NULL);
        get(s->raw,SQL_ATTR_PARAM_OPERATION_PTR,&l.operations,0,NULL);
        if(SQL_SUCCEEDED(get(s->raw,SQL_ATTR_PARAM_BIND_OFFSET_PTR,&offset,0,NULL)) && offset)l.offset=*offset;
    }
    return l;
}
static void *app_cell(const void *base,const ParameterBuffers *b,SQLULEN row,SQLULEN width){
    return base?(void*)((uintptr_t)base+b->layout.offset+row*(b->layout.stride?b->layout.stride:width)):NULL;
}
static void *raw_cell(BYTE *base,const ParameterBuffers *b,SQLULEN row,SQLULEN width){
    return base?base+row*(b->layout.stride?b->layout.stride:width):NULL;
}
static BOOL data_at_exec(SQLLEN n){return n==SQL_DATA_AT_EXEC || n<=SQL_LEN_DATA_AT_EXEC_OFFSET;}
static BOOL byte_span(SQLULEN count,SQLULEN stride,SQLULEN width,SIZE_T *out){
    if(!count || !width || (count-1)>(SIZE_MAX-width)/(stride?stride:width))return FALSE;
    *out=(count-1)*(stride?stride:width)+width;return TRUE;
}
static const DmError *wide_parameter_length(const WCHAR *w,SQLLEN length,int *chars,int *encoded){
    if(!w || (length<0 && length!=SQL_NTS) || (length!=SQL_NTS && (length&1)))return &bad_length;
    SIZE_T n=length==SQL_NTS?wide_length(w):(SQLULEN)length/sizeof(WCHAR);
    if(n>INT_MAX)return &bad_length;
    *chars=(int)n;*encoded=n?WideCharToMultiByte(CP_ACP,0,w,(int)n,NULL,0,NULL,NULL):0;
    return n && !*encoded?&encoding_error:NULL;
}
static SQLLEN parameter_input_length(const WideParameter *wide,const ParameterBuffers *b,SQLULEN row){
    SQLLEN *ind=app_cell(wide->app.indicator,b,row,sizeof(SQLLEN));
    if(ind && (!wide->separate_lengths || *ind==SQL_NULL_DATA))return *ind;
    SQLLEN *len=app_cell(wide->octets,b,row,sizeof(SQLLEN));return len?*len:SQL_NTS;
}
static const DmError *build_parameter_buffers(const WideParameter *wide,ParameterBuffers *b,UINT cp_width){
    const Parameter *p=&wide->app;
    SQLULEN count=b->layout.count,stride=b->layout.stride;
    if(!count)return &row_range;
    if(p->capacity>0)b->app_width=(SQLULEN)p->capacity;
    else if(p->column_size<(SQLULEN)INTPTR_MAX/sizeof(WCHAR)-1)b->app_width=(p->column_size+1)*sizeof(WCHAR);
    if(!b->app_width)b->app_width=sizeof(WCHAR);
    SQLULEN capacity=1;
    if(output_parameter(p->direction) && p->data){
        SQLULEN units=b->app_width/sizeof(WCHAR);
        if(units>((SQLULEN)INT_MAX-1)/cp_width)return &bad_length;
        capacity=units*cp_width+1;
    }
    SIZE_T span=0;
    if(!byte_span(count,stride,sizeof(SQLLEN),&span))return &no_memory;
    b->indicators=allocate(span);if(!b->indicators)return &no_memory;
    if(!byte_span(count,stride,b->app_width,&span))return &bad_length;
    for(SQLULEN i=0;i<count;++i){
        if(b->layout.operations && b->layout.operations[i]==SQL_PARAM_IGNORE)continue;
        SQLLEN *native=raw_cell(b->indicators,b,i,sizeof(SQLLEN));
        if(p->direction==SQL_PARAM_OUTPUT || p->direction==SQL_PARAM_OUTPUT_STREAM){*native=SQL_NULL_DATA;continue;}
        SQLLEN n=parameter_input_length(wide,b,i);
        if(data_at_exec(n)){
            /* 預告的是 UTF-16 位元組數。多位元組碼頁必須等應用程式送出資料才能知道編碼長度。 */
            *native=n<=SQL_LEN_DATA_AT_EXEC_OFFSET && cp_width==1?
                SQL_LEN_DATA_AT_EXEC(-(n-SQL_LEN_DATA_AT_EXEC_OFFSET)/2):SQL_DATA_AT_EXEC;
            continue;
        }
        if(n==SQL_NULL_DATA || n==SQL_DEFAULT_PARAM){*native=n;continue;}
        int chars=0,encoded=0;const DmError *e=wide_parameter_length(app_cell(p->data,b,i,b->app_width),n,&chars,&encoded);
        if(e)return e;
        *native=encoded;
        if((SQLULEN)encoded+1>capacity)capacity=(SQLULEN)encoded+1;
    }
    if(count>1 && stride && capacity>stride){
        /* 列式綁定由驅動套用相同列距，每列的獨立輸入不可覆蓋下一列。 */
        for(SQLULEN i=0;i<count;++i){
            SQLLEN n=*(SQLLEN*)raw_cell(b->indicators,b,i,sizeof(SQLLEN));
            if(n>=0 && (SQLULEN)n>=stride)return &bad_length;
        }
        capacity=stride;
    }
    b->capacity=(SQLLEN)capacity;
    if(!byte_span(count,stride,capacity,&span))return &no_memory;
    if(p->data){b->data=allocate(span);if(!b->data)return &no_memory;}
    for(SQLULEN i=0;b->data && i<count;++i){
        if(b->layout.operations && b->layout.operations[i]==SQL_PARAM_IGNORE)continue;
        SQLLEN native=*(SQLLEN*)raw_cell(b->indicators,b,i,sizeof(SQLLEN));if(native<=0)continue;
        SQLLEN n=parameter_input_length(wide,b,i);const WCHAR *w=app_cell(p->data,b,i,b->app_width);
        int chars=n!=SQL_NTS?(int)(n/2):(int)wide_length(w);
        if(!WideCharToMultiByte(CP_ACP,0,w,chars,raw_cell(b->data,b,i,capacity),(int)native,NULL,NULL))return &encoding_error;
    }
    return NULL;
}
static SQLRETURN prepare_bound_parameters(DmHandle *s,const DmError **error){
    ParameterLayout layout=parameter_layout(s);CPINFO cp;
    if(!GetCPInfo(CP_ACP,&cp) || !cp.MaxCharSize){*error=&encoding_error;return SQL_ERROR;}
    clear_parameter_stream(s);
    for(WideParameter *p=parameter_owner(s)->wide_params;p;p=p->next){
        ParameterBuffers fresh={0};fresh.layout=layout;
        *error=build_parameter_buffers(p,&fresh,cp.MaxCharSize);
        if(*error){free_parameter_buffers(&fresh);return SQL_ERROR;}
        Parameter bind=p->app;bind.c_type=SQL_C_CHAR;
        if(bind.data)bind.data=(void*)((uintptr_t)fresh.data-layout.offset);
        bind.indicator=(SQLLEN*)((uintptr_t)fresh.indicators-layout.offset);
        BOOL old=bind.capacity==SQL_SETPARAM_VALUE_MAX;
        bind.capacity=old?SQL_SETPARAM_VALUE_MAX:fresh.capacity;
        SQLRETURN rc=raw_parameter(s,&bind,old,error);
        if(!SQL_SUCCEEDED(rc)){free_parameter_buffers(&fresh);return rc;}
        free_parameter_buffers(&p->buffers);p->buffers=fresh;
    }
    return SQL_SUCCESS;
}
static const DmError *return_bound_parameters(DmHandle *s){
    const DmError *warning=NULL;
    for(WideParameter *p=parameter_owner(s)->wide_params;p;p=p->next){
        ParameterBuffers *b=&p->buffers;if(!b->indicators || !output_parameter(p->app.direction))continue;
        for(SQLULEN i=0;i<b->layout.count;++i){
            if(b->layout.operations && b->layout.operations[i]==SQL_PARAM_IGNORE)continue;
            SQLLEN n=*(SQLLEN*)raw_cell(b->indicators,b,i,sizeof(SQLLEN));
            SQLLEN *ind=app_cell(p->app.indicator,b,i,sizeof(SQLLEN));
            SQLLEN *len=p->separate_lengths?app_cell(p->octets,b,i,sizeof(SQLLEN)):ind;
            if(n<0 && n!=SQL_NO_TOTAL){if(ind)*ind=n;continue;}
            if(p->app.direction==SQL_PARAM_INPUT_OUTPUT && ind && data_at_exec(*ind))continue;
            const char *bytes=raw_cell(b->data,b,i,b->capacity);
            SQLLEN have=n;
            if(!bytes)have=0;
            else if(n==SQL_NO_TOTAL || n>=b->capacity){have=0;while(have+1<b->capacity && bytes[have])++have;}
            int chars=have?MultiByteToWideChar(CP_ACP,0,bytes,(int)have,NULL,0):0;
            if(have && !chars)return &encoding_error;
            BOOL partial=n==SQL_NO_TOTAL || n>=b->capacity || (!bytes && n);
            SQLLEN total=(SQLLEN)chars*2;
            if(partial){
                CPINFO cp;total=n>=0 && n<=INTPTR_MAX/2 && GetCPInfo(CP_ACP,&cp) && cp.MaxCharSize==1?n*2:SQL_NO_TOTAL;
            }
            if(p->separate_lengths && ind)*ind=0;
            if(len)*len=total;
            WCHAR *out=app_cell(p->app.data,b,i,b->app_width);if(!out)continue;
            SQLULEN room=p->app.capacity==SQL_SETPARAM_VALUE_MAX?b->app_width/2:(SQLULEN)p->app.capacity/2;
            if(room && (SQLULEN)chars<room){
                if(chars)MultiByteToWideChar(CP_ACP,0,bytes,(int)have,out,chars);
                out[chars]=0;
            }else if(room){
                WCHAR *full=allocate((SIZE_T)chars*sizeof(WCHAR));if(!full)return &no_memory;
                MultiByteToWideChar(CP_ACP,0,bytes,(int)have,full,chars);
                copy_chars(TRUE,out,(DWORD)room,full,(DWORD)chars);release(full);
            }
            if(partial || (chars && (SQLULEN)chars>=room))warning=&truncated;
        }
    }
    return warning;
}
SQLRETURN SQL_API aj_SQLExecute(SQLHSTMT id){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_execute,&s);if(rc!=SQL_SUCCESS)return rc;
    OneHandleFn fn=DM_PROC(s->binding->library,"SQLExecute",OneHandleFn);
    if(!fn)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    if(!s->binding->modern && s->legacy_paramset==1){s->legacy_param_count=1;if(s->params_processed)*s->params_processed=1;}
    if(parameter_owner(s)->wide_params && !s->async_op){
        const DmError *error=NULL;rc=prepare_bound_parameters(s,&error);
        if(!SQL_SUCCEEDED(rc))return finish_statement(s,rc,error,FALSE);
    }
    return finish_statement(s,fn(s->raw),NULL,FALSE);
}
/* 跨 SQLPutData 呼叫保留未成對的前導代理碼，並在非同步輪詢期間保留編碼後的位址。 */
static const DmError *encode_parameter_chunk(DmHandle *s,const WCHAR *text,SQLLEN n,BOOL flush){
    SIZE_T chars=n==SQL_NTS?wide_length(text):(SQLULEN)n/sizeof(WCHAR);
    if(chars>(SQLULEN)INT_MAX-1)return &bad_length;
    WCHAR leading=s->pending_surrogate,tail=0;
    if(!flush && chars && text[chars-1]>=0xd800 && text[chars-1]<=0xdbff)tail=text[--chars];
    WCHAR *joined=NULL;
    if(leading){
        joined=allocate((chars+1)*sizeof(WCHAR));if(!joined)return &no_memory;
        joined[0]=leading;for(SIZE_T i=0;i<chars;++i)joined[i+1]=text[i];
        ++chars;text=joined;
    }
    int bytes=chars?WideCharToMultiByte(CP_ACP,0,text,(int)chars,NULL,0,NULL,NULL):0;
    char *out=allocate((SIZE_T)bytes+1);
    if(!out){release(joined);return &no_memory;}
    if(chars && (!bytes || !WideCharToMultiByte(CP_ACP,0,text,(int)chars,out,bytes,NULL,NULL))){
        release(joined);release(out);return &encoding_error;
    }
    release(joined);s->put_text=(DriverText){out,bytes,TRUE};s->put_pending=TRUE;s->pending_surrogate=tail;return NULL;
}
typedef __typeof__(&SQLPutData) PutParameterFn;
static SQLRETURN send_parameter_chunk(DmHandle *s,PutParameterFn put){
    SQLRETURN rc=put(s->raw,s->put_text.data,s->put_text.length);
    if(rc!=SQL_STILL_EXECUTING){
        free_text(&s->put_text);s->put_text=(DriverText){0};s->put_pending=FALSE;
    }
    return rc;
}
SQLRETURN SQL_API aj_SQLPutData(SQLHSTMT id,SQLPOINTER value,SQLLEN length){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_put_data,&s);if(rc!=SQL_SUCCESS)return rc;
    PutParameterFn put=DM_PROC(s->binding->library,"SQLPutData",PutParameterFn);
    if(!put)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    if(!s->stream_param || !value || (length<0 && length!=SQL_NTS))
        return finish_statement(s,put(s->raw,value,length),NULL,FALSE);
    if(length!=SQL_NTS && (length&1))return finish_statement(s,SQL_ERROR,&bad_length,FALSE);
    if(!s->put_pending){
        const DmError *error=encode_parameter_chunk(s,value,length,FALSE);
        if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    }
    return finish_statement(s,send_parameter_chunk(s,put),NULL,FALSE);
}
static WideParameter *translate_parameter_token(DmHandle *s,SQLPOINTER *value){
    uintptr_t seen=(uintptr_t)*value;
    for(WideParameter *p=parameter_owner(s)->wide_params;p;p=p->next){
        ParameterBuffers *b=&p->buffers;if(!b->data)continue;
        SQLULEN stride=b->layout.stride?b->layout.stride:(SQLULEN)b->capacity;
        if(seen==(uintptr_t)b->data-b->layout.offset){*value=p->app.data;return p;}
        if(seen<(uintptr_t)b->data)continue;
        SQLULEN offset=seen-(uintptr_t)b->data;
        if(offset%stride || offset/stride>=b->layout.count)continue;
        *value=app_cell(p->app.data,b,offset/stride,b->app_width);return p;
    }
    return NULL;
}
SQLRETURN SQL_API aj_SQLParamData(SQLHSTMT id,SQLPOINTER *value){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_param_data,&s);if(rc!=SQL_SUCCESS)return rc;
    __typeof__(&SQLParamData) fn=DM_PROC(s->binding->library,"SQLParamData",__typeof__(&SQLParamData));
    if(!fn)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    if(s->pending_surrogate || s->put_pending){
        PutParameterFn put=DM_PROC(s->binding->library,"SQLPutData",PutParameterFn);
        if(!put)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
        if(!s->put_pending){
            const DmError *error=encode_parameter_chunk(s,NULL,0,TRUE);if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
        }
        rc=send_parameter_chunk(s,put);if(!SQL_SUCCEEDED(rc))return finish_statement(s,rc,NULL,FALSE);
    }
    rc=fn(s->raw,value);
    if(rc!=SQL_STILL_EXECUTING){
        s->stream_param=NULL;
        if(value && (rc==SQL_NEED_DATA || rc==SQL_PARAM_DATA_AVAILABLE))s->stream_param=translate_parameter_token(s,value);
    }
    return finish_statement(s,rc,NULL,FALSE);
}
