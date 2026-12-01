/* HDBC 在驅動尚未選定時保存設定。每次重新連線都依相同的值、字碼與長度契約重播。 */
typedef enum {attr_dword,attr_ulen,attr_word,attr_pointer,attr_text,attr_binary,attr_opaque} AttributeKind;
enum {only_before=1,only_after=2,read_only=4,local_attribute=8,no_default=16};
typedef struct {SQLINTEGER id;AttributeKind kind;unsigned flags;SQLULEN initial;} AttributeDef;
static const AttributeDef connection_attributes[]={
    {SQL_ATTR_ACCESS_MODE,attr_dword,0,SQL_MODE_DEFAULT},
    {SQL_ATTR_AUTOCOMMIT,attr_dword,0,SQL_AUTOCOMMIT_DEFAULT},
    {SQL_ATTR_ASYNC_ENABLE,attr_ulen,0,SQL_ASYNC_ENABLE_OFF},
    {SQL_ATTR_ASYNC_DBC_FUNCTIONS_ENABLE,attr_dword,0,SQL_ASYNC_DBC_ENABLE_OFF},
    {SQL_ATTR_ASYNC_DBC_EVENT,attr_pointer,0,0},
    {SQL_ATTR_AUTO_IPD,attr_dword,read_only|no_default,0},
    {SQL_ATTR_CONNECTION_DEAD,attr_dword,read_only|only_after,0},
    {SQL_ATTR_CONNECTION_TIMEOUT,attr_dword,0,0},
    {SQL_ATTR_CURRENT_CATALOG,attr_text,no_default,0},
    {SQL_ATTR_DISCONNECT_BEHAVIOR,attr_dword,local_attribute,SQL_DB_DEFAULT},
    {SQL_ATTR_ENLIST_IN_DTC,attr_pointer,only_after,0},
    {SQL_ATTR_ENLIST_IN_XA,attr_pointer,only_after,0},
    {SQL_ATTR_LOGIN_TIMEOUT,attr_dword,only_before,SQL_LOGIN_TIMEOUT_DEFAULT},
    {SQL_ATTR_METADATA_ID,attr_dword,0,SQL_FALSE},
    {SQL_ATTR_ODBC_CURSORS,attr_ulen,local_attribute|only_before,SQL_CUR_DEFAULT},
    {SQL_ATTR_PACKET_SIZE,attr_dword,only_before|no_default,0},
    {SQL_ATTR_QUIET_MODE,attr_pointer,0,0},
    {SQL_ATTR_TRACE,attr_dword,local_attribute,SQL_OPT_TRACE_DEFAULT},
    {SQL_ATTR_TRACEFILE,attr_text,local_attribute,0},
    {SQL_ATTR_TRANSLATE_LIB,attr_text,only_after,0},
    {SQL_ATTR_TRANSLATE_OPTION,attr_dword,only_after,0},
    {SQL_ATTR_TXN_ISOLATION,attr_dword,no_default,0},
};
typedef struct ConnectionSetting {
    struct ConnectionSetting *next;
    AttributeDef def;
    SQLINTEGER length,bytes;
    SQLULEN number;
    void *data;
    BOOL wide,option;
    DriverText converted;
} ConnectionSetting;
static const DmError attr_now={L"HY011",L"S1011",L"[AppleJuice][ODBC Driver Manager] Attribute cannot be set now"};
static BOOL vendor_connection_attr(SQLINTEGER id){return (id>=1000 && id<10000) || id>=SQL_DRIVER_CONN_ATTR_BASE;}
static BOOL legacy_connection_attr(SQLINTEGER id){
    return (id>=SQL_ACCESS_MODE && id<=SQL_PACKET_SIZE) || (id>=SQL_QUERY_TIMEOUT && id<=SQL_ROW_NUMBER) ||
           (id<=UINT16_MAX && vendor_connection_attr(id));
}
static BOOL describe_connection_attr(SQLINTEGER id,BOOL option,BOOL set,SQLINTEGER len,AttributeDef *def){
    for(unsigned i=0;i<sizeof(connection_attributes)/sizeof(*connection_attributes);++i)
        if(connection_attributes[i].id==id){*def=connection_attributes[i];return TRUE;}
    if(set && id>=SQL_QUERY_TIMEOUT && id<=SQL_ROW_NUMBER){
        *def=(AttributeDef){id,attr_ulen,no_default,0};return TRUE;
    }
    if(!vendor_connection_attr(id))return FALSE;
    AttributeKind kind=option?attr_opaque:(len>=0 || len==SQL_NTS)?attr_text:len<=SQL_LEN_BINARY_ATTR_OFFSET?attr_binary:
        len==SQL_IS_POINTER?attr_pointer:(len==SQL_IS_SMALLINT || len==SQL_IS_USMALLINT)?attr_word:attr_dword;
    *def=(AttributeDef){id,kind,no_default,0};return TRUE;
}
static const DmError *copy_connection_text(BOOL wide,const void *p,SQLINTEGER len,WCHAR **out,SQLINTEGER *bytes){
    if(!p)return &null_argument;
    if((len<0 && len!=SQL_NTS) || (wide && len>=0 && (len&1)))return &bad_length;
    SQLINTEGER units=len==SQL_NTS?SQL_NTS:len/(wide?2:1);
    DriverText text={0};
    const DmError *error=convert_driver_text(wide,TRUE,p,units,INT32_MAX/2,&text);
    if(!error){
        SIZE_T n=text.length==SQL_NTS?wide_length(text.data):(SIZE_T)text.length;
        if(n>INT32_MAX/2)error=&bad_length;
        else{
            *out=copy_range(text.data,n);
            if(*out)*bytes=(SQLINTEGER)(n*sizeof(WCHAR));else error=&no_memory;
        }
    }
    free_text(&text);return error;
}
static SQLRETURN connection_text_result(BOOL wide,const WCHAR *value,DWORD units,void *out,SQLINTEGER cap,
                                        SQLINTEGER *size,const DmError **error){
    unsigned width=wide?sizeof(WCHAR):1;
    if((cap<0 && cap!=SQL_NTS) || (wide && cap>=0 && (cap&1))){*error=&bad_length;return SQL_ERROR;}
    DWORD room=cap==SQL_NTS?INT32_MAX:(DWORD)cap;
    uint64_t bytes=(uint64_t)copy_chars(wide,out,room/width,value,units)*width;
    if(bytes>INT32_MAX){*error=&bad_length;return SQL_ERROR;}
    if(size)*size=(SQLINTEGER)bytes;
    if(out && bytes+width>room){*error=&truncated;return SQL_SUCCESS_WITH_INFO;}
    return SQL_SUCCESS;
}
#include "guest_odbc_connection_trace.inc"

static void free_setting(ConnectionSetting *s){
    if(!s)return;
    free_text(&s->converted);
    if(s->data){SecureZeroMemory(s->data,(SIZE_T)s->bytes);release(s->data);}
    release(s);
}
static void clear_connection_settings(DmHandle *d){
    while(d->settings){ConnectionSetting *s=d->settings;d->settings=s->next;free_setting(s);}
    free_setting(d->pending_setting);
}
static ConnectionSetting *find_setting(DmHandle *d,SQLINTEGER id){
    for(ConnectionSetting *s=d->settings;s;s=s->next)if(s->def.id==id)return s;
    return NULL;
}
static void remember_setting(DmHandle *d,ConnectionSetting *s){
    /* 保留應用程式最後設定的順序，驅動自訂屬性可以依賴先前的設定。 */
    ConnectionSetting **at=&d->settings;
    while(*at){
        if((*at)->def.id==s->def.id){ConnectionSetting *old=*at;*at=old->next;free_setting(old);}
        else at=&(*at)->next;
    }
    *at=s;
}
static BOOL may_pool_connection(DmHandle *d){
    ConnectionSetting *behavior=find_setting(d,SQL_ATTR_DISCONNECT_BEHAVIOR);
    return !behavior || behavior->number!=SQL_DB_DISCONNECT;
}
static BOOL hash_connection_settings(DmHandle *d,HCRYPTHASH hash){
    for(ConnectionSetting *s=d->settings;s;s=s->next){
        if(!CryptHashData(hash,(const BYTE*)&s->def.id,sizeof(s->def.id),0) ||
           !CryptHashData(hash,(const BYTE*)&s->def.kind,sizeof(s->def.kind),0) ||
           !CryptHashData(hash,(const BYTE*)&s->bytes,sizeof(s->bytes),0))return FALSE;
        if(s->data){
            if(s->bytes && !CryptHashData(hash,s->data,(DWORD)s->bytes,0))return FALSE;
        }else if(!CryptHashData(hash,(const BYTE*)&s->number,sizeof(s->number),0))return FALSE;
    }
    return TRUE;
}
static const DmError *make_setting(AttributeDef def,BOOL wide,BOOL option,void *value,SQLINTEGER len,ConnectionSetting **out){
    ConnectionSetting *s=allocate(sizeof(*s));if(!s)return &no_memory;
    s->def=def;s->wide=wide;s->option=option;s->length=len;
    const DmError *error=NULL;
    if(def.kind==attr_text){
        WCHAR *text=NULL;
        error=copy_connection_text(wide,value,len,&text,&s->bytes);s->data=text;
        if(!error && def.id==SQL_ATTR_TRANSLATE_LIB && !*text)error=&invalid_value;
    }else if(def.kind==attr_binary){
        s->bytes=(SQLINTEGER)((int64_t)SQL_LEN_BINARY_ATTR_OFFSET-len);
        if(s->bytes && !value)error=&null_argument;
        else if(!(s->data=allocate((SIZE_T)s->bytes+1)))error=&no_memory;
        else for(SQLINTEGER i=0;i<s->bytes;++i)((BYTE*)s->data)[i]=((BYTE*)value)[i];
    }else{
        s->number=(SQLULEN)(uintptr_t)value;
        switch(def.id){
        case SQL_ATTR_ACCESS_MODE:case SQL_ATTR_AUTOCOMMIT:case SQL_ATTR_ASYNC_ENABLE:case SQL_ATTR_METADATA_ID:
        case SQL_ATTR_ASYNC_DBC_FUNCTIONS_ENABLE:case SQL_ATTR_DISCONNECT_BEHAVIOR:
            if(s->number>1)error=&invalid_value;
            break;
        case SQL_ATTR_ODBC_CURSORS:if(s->number>SQL_CUR_USE_DRIVER)error=&invalid_value;break;
        }
    }
    if(error){free_setting(s);return error;}*out=s;return NULL;
}
static SQLRETURN write_setting(DriverBinding *b,SQLHANDLE raw,BOOL token,ConnectionSetting *s,const DmError **error){
    BOOL wide=s->wide;FARPROC proc=NULL;
    BOOL modern=token || b->modern;
    if(token)proc=text_proc(b->library,&wide,"SQLSetConnectAttrForDbcInfo","SQLSetConnectAttrForDbcInfoA","SQLSetConnectAttrForDbcInfoW");
    else if(modern)proc=text_proc(b->library,&wide,"SQLSetConnectAttr","SQLSetConnectAttrA","SQLSetConnectAttrW");
    if(!token && !proc && legacy_connection_attr(s->def.id)){
        modern=FALSE;wide=s->wide;
        proc=text_proc(b->library,&wide,"SQLSetConnectOption","SQLSetConnectOptionA","SQLSetConnectOptionW");
    }
    if(!proc){*error=!b->modern && !legacy_connection_attr(s->def.id)?&invalid_option:&no_function;return SQL_ERROR;}
    SQLINTEGER len=s->length;
    void *value=s->data?s->data:(void*)(uintptr_t)s->number;
    if(s->def.kind==attr_text){
        if(!s->converted.data){
            *error=field_input(TRUE,wide,s->data,s->length==SQL_NTS?SQL_NTS:s->bytes,&s->converted);
            if(*error)return SQL_ERROR;
        }
        value=s->converted.data;len=s->converted.length;
    }
    if(modern)return ((__typeof__(&SQLSetConnectAttr))(uintptr_t)proc)(raw,s->def.id,value,len);
    return ((__typeof__(&SQLSetConnectOption))(uintptr_t)proc)(raw,(SQLUSMALLINT)s->def.id,(SQLULEN)(uintptr_t)value);
}
static void finish_setting_input(ConnectionSetting *s){free_text(&s->converted);s->converted=(DriverText){0};}
static SQLRETURN apply_saved_setting(DriverBinding *binding,SQLHANDLE raw,BOOL token,ConnectionSetting *s,const DmError **error){
    /* 內部重播屬於建立連線的一部分。輪詢期間保留同一份緩衝區，讓出客體執行緒。 */
    SQLRETURN rc;
    do{
        rc=write_setting(binding,raw,token,s,error);
        if(rc==SQL_STILL_EXECUTING)Sleep(1);
    }while(rc==SQL_STILL_EXECUTING);
    finish_setting_input(s);return rc;
}
static void replay_connection_settings(DmHandle *d,ReplayPhase phase){
    if(phase!=replay_after_connect){
        d->attribute_warning=d->attribute_failed=FALSE;
        clear_driver_diagnostics(&d->attribute_diagnostics);
    }
    for(ConnectionSetting *s=d->settings;s;s=s->next){
        if((s->def.flags&local_attribute) || ((s->def.flags&only_after)!=0)!=(phase==replay_after_connect) ||
           (phase==replay_pooled && (s->def.flags&only_before)))continue;
        const DmError *error=NULL;SQLRETURN rc=apply_saved_setting(d->binding,d->raw,FALSE,s,&error);
        if(rc!=SQL_SUCCESS){
            d->attribute_warning=TRUE;
            if(!SQL_SUCCEEDED(rc))d->attribute_failed=TRUE;
            if(!error && warning_or_error(rc))collect_driver_diagnostics(d->binding,SQL_HANDLE_DBC,d->raw,NULL,&d->attribute_diagnostics);
        }
    }
}
static SQLRETURN set_token_attributes(DmHandle *d,SQLHANDLE token,DriverDiagnostics *diags){
    SQLRETURN result=SQL_SUCCESS;
    for(ConnectionSetting *s=d->settings;s;s=s->next){
        if(s->def.flags&(only_after|local_attribute))continue;
        const DmError *error=NULL;SQLRETURN rc=apply_saved_setting(d->binding,token,TRUE,s,&error);
        if(warning_or_error(rc) && !error)collect_driver_diagnostics(d->binding,driver_info_token,token,NULL,diags);
        if(!SQL_SUCCEEDED(rc))return rc;
        if(rc==SQL_SUCCESS_WITH_INFO)result=rc;
    }
    return result;
}
static SQLRETURN begin_attribute(SQLHDBC id,BOOL set,SQLINTEGER attr,BOOL wide,BOOL option,DmHandle **out){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *d=find_handle(SQL_HANDLE_DBC,id);
    SQLRETURN rc=SQL_INVALID_HANDLE;
    if(d){
        BOOL retry=set && d->connecting==set_attribute_method && d->pending_setting &&
            d->pending_setting->def.id==attr && d->pending_setting->wide==wide && d->pending_setting->option==option;
        const DmError *error=d->busy || d->parent->busy || d->active_calls || d->browse_open ||
            (d->connecting && !retry)?&sequence:NULL;
        for(DmHandle *s=handles;!error && s;s=s->next){
            if(s->type!=SQL_HANDLE_STMT || s->parent!=d)continue;
            if(s->async_op || s->need_data || s->canceling)error=&sequence;
            else if(set && attr==SQL_ATTR_ASYNC_ENABLE && s->executed)error=&attr_now;
        }
        if(error)rc=recorded(d,SQL_ERROR,error,0);
        else{d->busy=TRUE;*out=d;rc=SQL_SUCCESS;}
    }
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static SQLRETURN cached_attribute(const ConnectionSetting *s,AttributeDef def,BOOL wide,void *out,SQLINTEGER cap,
                                  SQLINTEGER *size,const DmError **error){
    if(!s && (def.flags&no_default))return SQL_NO_DATA;
    if(s && s->def.kind!=def.kind && (s->def.kind==attr_binary || s->def.kind==attr_text || def.kind==attr_binary || def.kind==attr_text)){
        *error=&invalid_value;return SQL_ERROR;
    }
    if(def.kind==attr_text)
        return connection_text_result(wide,s?s->data:L"",s?(DWORD)s->bytes/sizeof(WCHAR):0,out,cap,size,error);
    if(def.kind==attr_binary){
        SQLINTEGER available=(SQLINTEGER)((int64_t)SQL_LEN_BINARY_ATTR_OFFSET-cap);
        if(!s || available<0){*error=&bad_length;return SQL_ERROR;}
        if(size)*size=s->bytes;
        if(out){
            SQLINTEGER n=available<s->bytes?available:s->bytes;
            for(SQLINTEGER i=0;i<n;++i)((BYTE*)out)[i]=((const BYTE*)s->data)[i];
            if(n<s->bytes){*error=&truncated;return SQL_SUCCESS_WITH_INFO;}
        }
        return SQL_SUCCESS;
    }
    SQLULEN n=s?s->number:def.initial;
    if(def.kind==attr_dword){if(out)*(SQLUINTEGER*)out=(SQLUINTEGER)n;if(size)*size=sizeof(SQLUINTEGER);}
    else if(def.kind==attr_word){if(out)*(SQLUSMALLINT*)out=(SQLUSMALLINT)n;if(size)*size=sizeof(SQLUSMALLINT);}
    else{if(out)*(SQLULEN*)out=n;if(size)*size=sizeof(SQLULEN);}
    return SQL_SUCCESS;
}
static SQLRETURN read_driver_setting(DmHandle *d,AttributeDef def,BOOL wide,BOOL option,void *out,SQLINTEGER cap,
                                     SQLINTEGER *size,SQLRETURN *native,const DmError **error){
    BOOL driver_wide=wide;
    FARPROC proc=d->binding->modern?text_proc(d->binding->library,&driver_wide,"SQLGetConnectAttr","SQLGetConnectAttrA","SQLGetConnectAttrW"):NULL;
    if(proc){
        GetAttributeFn get=(GetAttributeFn)(uintptr_t)proc;
        if(def.kind==attr_text && wide!=driver_wide)
            return converted_field_text((TextField){d->raw,def.id,0,NULL,get},driver_wide,wide,out,cap,size,native,error);
        *native=get(d->raw,def.id,out,cap,size);return *native;
    }
    if(!legacy_connection_attr(def.id) && def.id!=SQL_ATTR_CONNECTION_DEAD){*error=&invalid_option;return SQL_ERROR;}
    driver_wide=wide;
    proc=text_proc(d->binding->library,&driver_wide,"SQLGetConnectOption","SQLGetConnectOptionA","SQLGetConnectOptionW");
    if(!proc){*error=&no_function;return SQL_ERROR;}
    __typeof__(&SQLGetConnectOption) get=(__typeof__(&SQLGetConnectOption))(uintptr_t)proc;
    if(def.kind==attr_text){
        WCHAR buffer[SQL_MAX_OPTION_STRING_LENGTH+1];buffer[0]=0;
        *native=get(d->raw,(SQLUSMALLINT)def.id,buffer);
        if(!SQL_SUCCEEDED(*native))return *native;
        if(driver_wide)buffer[SQL_MAX_OPTION_STRING_LENGTH]=0;
        else ((BYTE*)buffer)[SQL_MAX_OPTION_STRING_LENGTH]=0;
        DriverText text={0};
        *error=convert_driver_text(driver_wide,TRUE,buffer,SQL_NTS,INT32_MAX/2,&text);
        SQLRETURN rc=*error?SQL_ERROR:connection_text_result(wide,text.data,(DWORD)wide_length(text.data),out,cap,size,error);
        free_text(&text);return rc==SQL_SUCCESS?*native:rc;
    }
    /* 舊驅動不接收長度。已知純量先用對齊的暫存取得，再依 Windows 型別寫回。 */
    if(def.kind==attr_opaque || def.kind==attr_binary){
        if(!out){*error=&null_argument;return SQL_ERROR;}
        if(!option && def.kind==attr_binary){*error=&optional_feature;return SQL_ERROR;}
        *native=get(d->raw,(SQLUSMALLINT)def.id,out);return *native;
    }
    SQLULEN n=0;*native=get(d->raw,(SQLUSMALLINT)def.id,&n);
    if(SQL_SUCCEEDED(*native)){
        ConnectionSetting result={.def=def,.number=n};
        cached_attribute(&result,def,wide,out,cap,size,error);
    }
    return *native;
}
static SQLRETURN get_connection_attr(BOOL wide,BOOL option,SQLHDBC id,SQLINTEGER attr,void *out,SQLINTEGER cap,SQLINTEGER *size){
    if(attr==SQL_ATTR_TRACE || attr==SQL_ATTR_TRACEFILE)return trace_attribute(FALSE,wide,id,attr,out,cap,size);
    DmHandle *d=NULL;SQLRETURN rc=begin_attribute(id,FALSE,attr,wide,option,&d);
    if(rc!=SQL_SUCCESS)return rc;
    const DmError *error=NULL;SQLRETURN native=SQL_SUCCESS;
    AttributeDef def={0};ConnectionSetting *saved=find_setting(d,attr);
    if(!describe_connection_attr(attr,option,FALSE,cap,&def))error=&invalid_option;
    else if(!d->connected && (def.flags&only_after))error=&not_connected;
    else if(def.kind==attr_text && ((cap<0 && cap!=SQL_NTS) || (wide && cap>=0 && (cap&1))))error=&bad_length;
    else if(!d->connected || (def.flags&local_attribute)){
        if(option && saved && def.kind==attr_opaque)def.kind=saved->def.kind;
        rc=cached_attribute(saved,def,wide,out,cap,size,&error);
    }else rc=read_driver_setting(d,def,wide,option,out,cap,size,&native,&error);
    if(error && error!=&truncated)rc=SQL_ERROR;
    return finish_connected_query(d,native,rc,error);
}
static SQLRETURN set_connection_attr(BOOL wide,BOOL option,SQLHDBC id,SQLINTEGER attr,void *value,SQLINTEGER len){
    if(attr==SQL_ATTR_TRACE || attr==SQL_ATTR_TRACEFILE)return trace_attribute(TRUE,wide,id,attr,value,len,NULL);
    DmHandle *d=NULL;SQLRETURN rc=begin_attribute(id,TRUE,attr,wide,option,&d);
    if(rc!=SQL_SUCCESS)return rc;
    const DmError *error=NULL;SQLRETURN native=SQL_SUCCESS;
    ConnectionSetting *s=d->pending_setting;
    AttributeDef def={0};
    if(!s){
        if(!describe_connection_attr(attr,option,TRUE,len,&def) || (def.flags&read_only))error=&invalid_option;
        else if(!d->connected && (def.flags&only_after))error=&not_connected;
        else if(d->connected && (def.flags&only_before))error=&attr_now;
        else error=make_setting(def,wide,option,value,len,&s);
    }
    if(!error && d->connected && !(s->def.flags&local_attribute))native=write_setting(d->binding,d->raw,FALSE,s,&error);
    rc=error?SQL_ERROR:native;
    d->connecting=rc==SQL_STILL_EXECUTING?set_attribute_method:connect_idle;
    d->pending_setting=rc==SQL_STILL_EXECUTING?s:NULL;
    if(rc!=SQL_STILL_EXECUTING && s){
        finish_setting_input(s);
        if(SQL_SUCCEEDED(rc)){
            if(d->connected && attr==SQL_ATTR_AUTOCOMMIT && s->number==SQL_AUTOCOMMIT_ON){
                ConnectionSetting *old=find_setting(d,attr);
                if(old && old->number==SQL_AUTOCOMMIT_OFF)complete_cursor_transaction(d,SQL_COMMIT);
            }
            remember_setting(d,s);
            /* 活躍期間改變實體連線後，不能再按舊屬性歸還待用池。 */
            if(d->pool_entry){drop_pool_entry(d->pool_entry);d->pool_entry=NULL;}
        }else free_setting(s);
    }
    return finish_connected_query(d,native,rc,error);
}
#define CONNECTION_ATTR_VARIANTS(suffix,wide) \
SQLRETURN SQL_API aj_SQLGetConnectAttr##suffix(SQLHDBC d,SQLINTEGER attr,SQLPOINTER out,SQLINTEGER cap,SQLINTEGER *size){ \
    return get_connection_attr(wide,FALSE,d,attr,out,cap,size); \
} \
SQLRETURN SQL_API aj_SQLSetConnectAttr##suffix(SQLHDBC d,SQLINTEGER attr,SQLPOINTER value,SQLINTEGER bytes){ \
    return set_connection_attr(wide,FALSE,d,attr,value,bytes); \
} \
SQLRETURN SQL_API aj_SQLGetConnectOption##suffix(SQLHDBC d,SQLUSMALLINT opt,SQLPOINTER out){ \
    return get_connection_attr(wide,TRUE,d,opt,out,SQL_MAX_OPTION_STRING_LENGTH*(wide?2:1),NULL); \
} \
SQLRETURN SQL_API aj_SQLSetConnectOption##suffix(SQLHDBC d,SQLUSMALLINT opt,SQLULEN value){ \
    SQLINTEGER len=opt==SQL_ATTR_TRACEFILE || opt==SQL_ATTR_CURRENT_CATALOG || opt==SQL_ATTR_TRANSLATE_LIB?SQL_NTS:0; \
    return set_connection_attr(wide,TRUE,d,opt,(void*)(uintptr_t)value,len); \
}
CONNECTION_ATTR_VARIANTS(,FALSE)
CONNECTION_ATTR_VARIANTS(A,FALSE)
CONNECTION_ATTR_VARIANTS(W,TRUE)
#undef CONNECTION_ATTR_VARIANTS
