/* SQLGetDiagRec 的索引不會消耗診斷。舊 SQLError 另有逐筆讀取的位置。 */
typedef struct {const WCHAR *state,*message;SQLINTEGER native;WCHAR legacy[6];} DiagnosticView;
/* ODBC 2 應用程式看到 ODBC 3 驅動的 SQLSTATE 時依規格附錄的對照表換回 2.x 代碼（HY→S1、42Sxx→S00xx 等）。
   07009 在 2.x 依函式分成 S1002／S1093，紀錄不保存來源函式，維持原值。 */
static const WCHAR *legacy_driver_state(const WCHAR *state,WCHAR *buffer){
    static const WCHAR table[][2][6]={
        {L"07005",L"24000"},{L"07S01",L"S1009"},{L"22007",L"22008"},{L"22018",L"22005"},{L"42S01",L"S0001"},
        {L"42S02",L"S0002"},{L"42S11",L"S0011"},{L"42S12",L"S0012"},{L"42S21",L"S0021"},{L"42S22",L"S0022"},
        {L"HY007",L"S1010"},{L"HY024",L"S1009"},{L"HYT01",L"S1T00"}};
    static const WCHAR general[][4]={L"000",L"001",L"003",L"004",L"008",L"009",L"010",L"011",L"012",L"090",
        L"091",L"092",L"096",L"097",L"098",L"099",L"100",L"101",L"103",L"104",L"105",L"106",L"107",L"109",L"110",
        L"111",L"C00",L"T00"};
    for(unsigned i=0;i<sizeof(table)/sizeof(*table);++i){
        unsigned k=0;while(k<5 && state[k]==table[i][0][k])++k;
        if(k==5)return table[i][1];
    }
    if(state[0]!='H' || state[1]!='Y')return state;
    for(unsigned i=0;i<sizeof(general)/sizeof(*general);++i){
        if(state[2]!=general[i][0] || state[3]!=general[i][1] || state[4]!=general[i][2])continue;
        buffer[0]='S';buffer[1]='1';buffer[2]=state[2];buffer[3]=state[3];buffer[4]=state[4];buffer[5]=0;
        return buffer;
    }
    return state;
}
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
    v->state=r->state;v->message=r->message;v->native=r->native;
    if(h->version==SQL_OV_ODBC2 && h->binding && h->binding->modern)v->state=legacy_driver_state(r->state,v->legacy);
    return TRUE;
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
