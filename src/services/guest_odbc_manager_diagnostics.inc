/* SQLGetDiagRec 的索引不會消耗診斷。舊 SQLError 另有逐筆讀取的位置。 */
typedef struct {const WCHAR *state,*message;SQLINTEGER native;} DiagnosticView;
static BOOL diagnostic_view(const DmHandle *h,SQLSMALLINT index,DiagnosticView *v){
    if(index<=0)return FALSE;
    if(h->diagnostic){
        if(index==1){
            v->state=h->version==SQL_OV_ODBC2?h->diagnostic->legacy:h->diagnostic->state;
            v->message=h->diagnostic->message;v->native=h->native;return TRUE;
        }
        --index;
    }
    if(index>h->driver_diagnostics.count)return FALSE;
    const DriverRecord *r=&h->driver_diagnostics.rows[index-1];
    v->state=r->state;v->message=r->message;v->native=r->native;return TRUE;
}
static SQLRETURN diag_record(BOOL wide,DmHandle *h,SQLSMALLINT index,void *state,SQLINTEGER *native,
                             void *message,SQLSMALLINT cap,SQLSMALLINT *len){
    if(!h)return SQL_INVALID_HANDLE;
    if(index<=0 || cap<0)return SQL_ERROR;
    DiagnosticView entry;
    if(!diagnostic_view(h,index,&entry))return SQL_NO_DATA;
    if(state)copy_text(wide,state,6,entry.state);
    if(native)*native=entry.native;
    DWORD size=copy_text(wide,message,(DWORD)cap,entry.message);
    if(len)*len=(SQLSMALLINT)size;
    return message && size>=(DWORD)cap?SQL_SUCCESS_WITH_INFO:SQL_SUCCESS;
}
static SQLRETURN diag_field(BOOL wide,DmHandle *h,SQLSMALLINT index,SQLSMALLINT field,void *out,
                            SQLSMALLINT bytes,SQLSMALLINT *len){
    if(!h)return SQL_INVALID_HANDLE;
    if(field==SQL_DIAG_RETURNCODE){if(out)*(SQLRETURN*)out=h->last_return;return SQL_SUCCESS;}
    if(field==SQL_DIAG_NUMBER){if(out)*(SQLINTEGER*)out=(h->diagnostic!=NULL)+h->driver_diagnostics.count;return SQL_SUCCESS;}
    if(field==SQL_DIAG_ROW_COUNT || field==SQL_DIAG_CURSOR_ROW_COUNT || field==SQL_DIAG_DYNAMIC_FUNCTION ||
       field==SQL_DIAG_DYNAMIC_FUNCTION_CODE)return SQL_ERROR;
    if(index<=0)return SQL_ERROR;
    DiagnosticView entry;
    if(!diagnostic_view(h,index,&entry))return SQL_NO_DATA;
    const WCHAR *s=entry.state;
    switch(field){
    case SQL_DIAG_NATIVE:if(out)*(SQLINTEGER*)out=entry.native;return SQL_SUCCESS;
    case SQL_DIAG_SQLSTATE:break;
    case SQL_DIAG_MESSAGE_TEXT:s=entry.message;break;
    case SQL_DIAG_ROW_NUMBER:if(h->type!=SQL_HANDLE_STMT)return SQL_ERROR;
        if(out)*(SQLLEN*)out=SQL_NO_ROW_NUMBER;
        return SQL_SUCCESS;
    case SQL_DIAG_COLUMN_NUMBER:if(h->type!=SQL_HANDLE_STMT)return SQL_ERROR;
        if(out)*(SQLINTEGER*)out=SQL_NO_COLUMN_NUMBER;
        return SQL_SUCCESS;
    case SQL_DIAG_CONNECTION_NAME:case SQL_DIAG_SERVER_NAME:s=L"";break;
    case SQL_DIAG_CLASS_ORIGIN:s=(s[0]=='I' && s[1]=='M')?L"ODBC 3.0":L"ISO 9075";break;
    case SQL_DIAG_SUBCLASS_ORIGIN:
        s=(s[0]=='I' && s[1]=='M') || s[0]=='S' || h->diagnostic==&bad_length || h->diagnostic==&bad_direction?L"ODBC 3.0":L"ISO 9075";break;
    default:return SQL_ERROR;
    }
    if(bytes<0)return SQL_ERROR;
    const DWORD width=wide?(DWORD)sizeof(WCHAR):1u;
    DWORD size=copy_text(wide,out,(DWORD)bytes/width,s)*width;
    if(len)*len=(SQLSMALLINT)size;
    return out && size+width>(DWORD)bytes?SQL_SUCCESS_WITH_INFO:SQL_SUCCESS;
}
static SQLRETURN manager_diag_field(BOOL wide,SQLSMALLINT type,SQLHANDLE id,SQLSMALLINT rec,SQLSMALLINT field,
                                    SQLPOINTER out,SQLSMALLINT bytes,SQLSMALLINT *len);
#define DM_DIAGNOSTICS(suffix,wide,char_type) \
SQLRETURN SQL_API aj_SQLGetDiagRec##suffix(SQLSMALLINT type,SQLHANDLE id,SQLSMALLINT rec,char_type *state, \
    SQLINTEGER *native,char_type *text,SQLSMALLINT cap,SQLSMALLINT *len){ \
    AcquireSRWLockShared(&handles_lock); \
    SQLRETURN result=diag_record(wide,find_handle(type,id),rec,state,native,text,cap,len); \
    ReleaseSRWLockShared(&handles_lock);return result; \
} \
SQLRETURN SQL_API aj_SQLGetDiagField##suffix(SQLSMALLINT type,SQLHANDLE id,SQLSMALLINT rec,SQLSMALLINT field, \
    SQLPOINTER out,SQLSMALLINT bytes,SQLSMALLINT *len){ \
    return manager_diag_field(wide,type,id,rec,field,out,bytes,len); \
} \
SQLRETURN SQL_API aj_SQLError##suffix(SQLHENV env,SQLHDBC dbc,SQLHSTMT stmt,char_type *state,SQLINTEGER *native, \
    char_type *text,SQLSMALLINT cap,SQLSMALLINT *len){ \
    AcquireSRWLockExclusive(&handles_lock); \
    DmHandle *h=stmt?find_handle(SQL_HANDLE_STMT,stmt):dbc?find_handle(SQL_HANDLE_DBC,dbc):find_handle(SQL_HANDLE_ENV,env); \
    SQLRETURN result=h && h->consumed==INT16_MAX?SQL_NO_DATA:diag_record(wide,h,h?h->consumed+1:1,state,native,text,cap,len); \
    if(h && SQL_SUCCEEDED(result))++h->consumed; \
    ReleaseSRWLockExclusive(&handles_lock);return result; \
}
DM_DIAGNOSTICS(,FALSE,SQLCHAR)
DM_DIAGNOSTICS(A,FALSE,SQLCHAR)
DM_DIAGNOSTICS(W,TRUE,SQLWCHAR)
#undef DM_DIAGNOSTICS
