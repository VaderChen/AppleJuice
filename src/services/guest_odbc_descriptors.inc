/* 描述子和敘述共用連線上的驅動。驅動呼叫在鎖外執行，完成後才發布診斷。 */
static const DmError readonly_ird={L"HY016",L"S1016",L"[AppleJuice][ODBC Driver Manager] Cannot modify an implementation row descriptor"};
static BOOL available_descriptor(DmHandle *h){
    return !h->busy && !h->parent->busy && !h->parent->connecting && !descriptor_in_use(h,NULL);
}
static void pin_descriptor(DmHandle *h){h->busy=TRUE;++h->parent->active_calls;}
static void unpin_descriptor(DmHandle *h){h->busy=FALSE;--h->parent->active_calls;}
static SQLRETURN begin_descriptor(SQLHDESC id,DmHandle **out){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=find_handle(SQL_HANDLE_DESC,id);
    SQLRETURN rc=SQL_INVALID_HANDLE;
    if(h){
        if(!available_descriptor(h))rc=recorded(h,SQL_ERROR,&sequence,0);
        else{pin_descriptor(h);*out=h;rc=SQL_SUCCESS;}
    }
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static SQLRETURN finish_descriptor(DmHandle *h,SQLRETURN driver_rc,SQLRETURN rc,const DmError *error){
    DriverDiagnostics diags={0};
    if(warning_or_error(driver_rc))collect_driver_diagnostics(h->binding,SQL_HANDLE_DESC,h->raw,h->parent->raw,&diags);
    if(rc==SQL_ERROR && !error && !diags.count)error=&driver_error;
    AcquireSRWLockExclusive(&handles_lock);
    recorded(h,rc,error,0);h->driver_diagnostics=diags;unpin_descriptor(h);
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
typedef __typeof__(&SQLGetDescField) GetDescFieldFn;
typedef __typeof__(&SQLSetDescField) SetDescFieldFn;
static GetDescFieldFn desc_get_proc(DmHandle *h,BOOL *wide){
    return (GetDescFieldFn)(uintptr_t)text_proc(h->binding->library,wide,"SQLGetDescField","SQLGetDescFieldA","SQLGetDescFieldW");
}
static SetDescFieldFn desc_set_proc(DmHandle *h,BOOL *wide){
    return (SetDescFieldFn)(uintptr_t)text_proc(h->binding->library,wide,"SQLSetDescField","SQLSetDescFieldA","SQLSetDescFieldW");
}
typedef SQLRETURN (SQL_API *GetAttributeFn)(SQLHANDLE,SQLINTEGER,void*,SQLINTEGER,SQLINTEGER*);
typedef struct {
    SQLHANDLE handle;
    SQLINTEGER field;
    SQLSMALLINT record;
    GetDescFieldFn get_field;
    GetAttributeFn get_attr;
} TextField;
/* SQLGetDescField 和屬性的容量都是 SQLINTEGER 位元組。異寬時先讀完整值。 */
static SQLRETURN read_field_text(TextField f,BOOL wide,DriverText *utf,const DmError **error){
    SQLINTEGER unit=wide?(SQLINTEGER)sizeof(WCHAR):1,cap=256;
    for(;;){
        void *buffer=allocate((SIZE_T)cap+sizeof(WCHAR));
        if(!buffer){*error=&no_memory;return SQL_ERROR;}
        SQLINTEGER bytes=0;
        SQLRETURN rc=f.get_field?f.get_field(f.handle,f.record,(SQLSMALLINT)f.field,buffer,cap,&bytes):
                                 f.get_attr(f.handle,f.field,buffer,cap,&bytes);
        if(!SQL_SUCCEEDED(rc)){release(buffer);return rc;}
        if(bytes==SQL_NO_TOTAL){
            SQLINTEGER n=0,max=cap/unit;
            while(n<max && (wide?((WCHAR*)buffer)[n]!=0:((BYTE*)buffer)[n]!=0))++n;
            if(rc==SQL_SUCCESS || n<max-1)bytes=n*unit;
        }
        if(bytes==SQL_NO_TOTAL || bytes>=cap){
            release(buffer);
            if(bytes>INT32_MAX-unit || (bytes<0 && cap>INT32_MAX/2)){*error=&bad_length;return SQL_ERROR;}
            cap=bytes<0?cap*2:bytes+unit;continue;
        }
        if(bytes<0 || bytes%unit){release(buffer);*error=&bad_length;return SQL_ERROR;}
        if(wide)*utf=(DriverText){buffer,bytes/unit,TRUE};
        else{*error=convert_driver_text(FALSE,TRUE,buffer,bytes,INT32_MAX,utf);release(buffer);}
        return *error?SQL_ERROR:rc;
    }
}
static SQLRETURN converted_field_text(TextField f,BOOL driver_wide,BOOL wide,void *out,SQLINTEGER cap,SQLINTEGER *size,
                                      SQLRETURN *driver_rc,const DmError **error){
    DriverText utf={0};
    *driver_rc=read_field_text(f,driver_wide,&utf,error);SQLRETURN rc=*driver_rc;
    if(SQL_SUCCEEDED(rc)){
        unsigned unit=wide?sizeof(WCHAR):1;
        DWORD room=cap==SQL_NTS?INT32_MAX:(DWORD)cap;
        uint64_t bytes=(uint64_t)copy_chars(wide,out,room/unit,utf.data,(DWORD)utf.length)*unit;
        if(bytes>INT32_MAX){*error=&bad_length;rc=SQL_ERROR;}
        else{
            if(size)*size=(SQLINTEGER)bytes;
            if(out && bytes+unit>room){*error=&truncated;rc=SQL_SUCCESS_WITH_INFO;}
        }
    }
    free_text(&utf);return rc;
}
static const DmError *field_input(BOOL wide,BOOL driver_wide,void *value,SQLINTEGER bytes,DriverText *arg){
    SQLINTEGER len=bytes==SQL_NTS?SQL_NTS:wide?bytes/(SQLINTEGER)sizeof(WCHAR):bytes;
    const DmError *error=convert_driver_text(wide,driver_wide,value,len,INT32_MAX/(driver_wide?2:1),arg);
    if(!error && driver_wide && arg->length>=0)arg->length*=(SQLINTEGER)sizeof(WCHAR);
    return error;
}
static BOOL private_text(SQLINTEGER field,SQLINTEGER base,SQLINTEGER bytes){
    return field>=base && (bytes>=0 || bytes==SQL_NTS);
}
static SQLRETURN get_desc_field(BOOL wide,SQLHDESC id,SQLSMALLINT rec,SQLSMALLINT field,void *out,SQLINTEGER cap,SQLINTEGER *size){
    DmHandle *h=NULL;SQLRETURN rc=begin_descriptor(id,&h);if(rc!=SQL_SUCCESS)return rc;
    if(parameter_descriptor_field(h,rec,field,out,size))return finish_descriptor(h,SQL_SUCCESS,SQL_SUCCESS,NULL);
    BOOL driver_wide=wide;GetDescFieldFn get=desc_get_proc(h,&driver_wide);
    if(!get)return finish_descriptor(h,SQL_SUCCESS,SQL_ERROR,&no_function);
    BOOL vendor=private_text(field,SQL_DRIVER_DESC_FIELD_BASE,cap);
    BOOL string=vendor || text_column_field((SQLUSMALLINT)field);
    if(string && ((cap<0 && !(vendor && cap==SQL_NTS)) || (wide && cap>=0 && (cap&1))))return finish_descriptor(h,SQL_SUCCESS,SQL_ERROR,&bad_length);
    if(!string || driver_wide==wide){
        rc=get(h->raw,rec,field,out,cap,size);return finish_descriptor(h,rc,rc,NULL);
    }
    const DmError *error=NULL;SQLRETURN driver_rc;
    rc=converted_field_text((TextField){h->raw,field,rec,get,NULL},driver_wide,wide,out,cap,size,&driver_rc,&error);
    return finish_descriptor(h,driver_rc,rc,error);
}
static SQLRETURN set_desc_field(BOOL wide,SQLHDESC id,SQLSMALLINT rec,SQLSMALLINT field,void *value,SQLINTEGER bytes){
    DmHandle *h=NULL;SQLRETURN rc=begin_descriptor(id,&h);if(rc!=SQL_SUCCESS)return rc;
    BOOL driver_wide=wide;SetDescFieldFn set=desc_set_proc(h,&driver_wide);
    BOOL string=text_column_field((SQLUSMALLINT)field) || private_text(field,SQL_DRIVER_DESC_FIELD_BASE,bytes);
    if(!set)return finish_descriptor(h,SQL_SUCCESS,SQL_ERROR,&no_function);
    if(string && ((bytes<0 && bytes!=SQL_NTS) || (wide && bytes>=0 && (bytes&1))))
        return finish_descriptor(h,SQL_SUCCESS,SQL_ERROR,&bad_length);
    DriverText arg={value,bytes,FALSE};
    if(string && value && wide!=driver_wide){
        const DmError *error=field_input(wide,driver_wide,value,bytes,&arg);
        if(error){free_text(&arg);return finish_descriptor(h,SQL_SUCCESS,SQL_ERROR,error);}
    }
    BOOL type_field=field==SQL_DESC_CONCISE_TYPE || field==SQL_DESC_TYPE;
    BOOL mapped_type=type_field && parameter_descriptor_field(h,rec,field,NULL,NULL);
    if(mapped_type && (intptr_t)value!=SQL_C_WCHAR){
        rc=restore_parameter_record(h,rec);if(!SQL_SUCCEEDED(rc)){free_text(&arg);return finish_descriptor(h,rc,rc,NULL);}
    }
    if(mapped_type && (intptr_t)value==SQL_C_WCHAR)arg.data=(void*)(intptr_t)SQL_C_CHAR;
    rc=set(h->raw,rec,field,arg.data,arg.length);
    if(SQL_SUCCEEDED(rc)){
        if(mapped_type && (intptr_t)value!=SQL_C_WCHAR)forget_parameter_record(h,rec);
        else parameter_descriptor_write(h,rec,field,value);
    }
    if(!rec && field==SQL_DESC_DATA_PTR && SQL_SUCCEEDED(rc))h->bookmark_record=value!=NULL;
    free_text(&arg);return finish_descriptor(h,rc,rc,NULL);
}
static SQLRETURN get_desc_rec(BOOL wide,SQLHDESC id,SQLSMALLINT rec,void *name,SQLSMALLINT cap,SQLSMALLINT *size,
                              SQLSMALLINT *type,SQLSMALLINT *sub,SQLLEN *length,SQLSMALLINT *precision,SQLSMALLINT *scale,SQLSMALLINT *nullable){
    DmHandle *h=NULL;SQLRETURN rc=begin_descriptor(id,&h);if(rc!=SQL_SUCCESS)return rc;
    BOOL driver_wide=wide;
    __typeof__(&SQLGetDescRec) get=(__typeof__(&SQLGetDescRec))(uintptr_t)text_proc(h->binding->library,&driver_wide,
                                                        "SQLGetDescRec","SQLGetDescRecA","SQLGetDescRecW");
    if(!get)return finish_descriptor(h,SQL_SUCCESS,SQL_ERROR,&no_function);
    ResultText v;const DmError *error=result_text(h,wide,driver_wide,FALSE,name,cap,size,&v);
    if(error)return finish_descriptor(h,SQL_SUCCESS,SQL_ERROR,error);
    SQLRETURN raw=get(h->raw,rec,v.driver_target,v.driver_capacity,v.driver_length,type,sub,length,precision,scale,nullable);
    if(SQL_SUCCEEDED(raw) && type)parameter_descriptor_field(h,rec,SQL_DESC_TYPE,type,NULL);
    rc=convert_result_output(h,raw,&v,&error);release(h->output_text);h->output_text=NULL;
    return finish_descriptor(h,raw,rc,error);
}
#define DESC_VARIANTS(suffix,T,wide) \
SQLRETURN SQL_API aj_SQLGetDescField##suffix(SQLHDESC h,SQLSMALLINT n,SQLSMALLINT f,SQLPOINTER p,SQLINTEGER cap,SQLINTEGER *size){ \
    return get_desc_field(wide,h,n,f,p,cap,size); \
} \
SQLRETURN SQL_API aj_SQLSetDescField##suffix(SQLHDESC h,SQLSMALLINT n,SQLSMALLINT f,SQLPOINTER p,SQLINTEGER size){ \
    return set_desc_field(wide,h,n,f,p,size); \
} \
SQLRETURN SQL_API aj_SQLGetDescRec##suffix(SQLHDESC h,SQLSMALLINT n,T *p,SQLSMALLINT cap,SQLSMALLINT *size,SQLSMALLINT *type, \
        SQLSMALLINT *sub,SQLLEN *length,SQLSMALLINT *prec,SQLSMALLINT *scale,SQLSMALLINT *nullable){ \
    return get_desc_rec(wide,h,n,p,cap,size,type,sub,length,prec,scale,nullable); \
}
DESC_VARIANTS(,SQLCHAR,FALSE)
DESC_VARIANTS(A,SQLCHAR,FALSE)
DESC_VARIANTS(W,SQLWCHAR,TRUE)
#undef DESC_VARIANTS
SQLRETURN SQL_API aj_SQLSetDescRec(SQLHDESC id,SQLSMALLINT n,SQLSMALLINT type,SQLSMALLINT sub,SQLLEN length,
                                   SQLSMALLINT prec,SQLSMALLINT scale,SQLPOINTER data,SQLLEN *size,SQLLEN *indicator){
    DmHandle *h=NULL;SQLRETURN rc=begin_descriptor(id,&h);if(rc!=SQL_SUCCESS)return rc;
    __typeof__(&SQLSetDescRec) set=DM_PROC(h->binding->library,"SQLSetDescRec",__typeof__(&SQLSetDescRec));
    if(!set)return finish_descriptor(h,SQL_SUCCESS,SQL_ERROR,&no_function);
    BOOL mapped=type==SQL_C_WCHAR && parameter_descriptor_field(h,n,SQL_DESC_TYPE,NULL,NULL);
    rc=set(h->raw,n,mapped?SQL_C_CHAR:type,sub,length,prec,scale,data,size,indicator);
    if(SQL_SUCCEEDED(rc)){
        if(mapped)update_parameter_record(h,n,length,data,size,indicator);
        else forget_parameter_record(h,n);
    }
    if(!n && SQL_SUCCEEDED(rc))h->bookmark_record=data!=NULL;
    return finish_descriptor(h,rc,rc,NULL);
}
#include "guest_odbc_copy_descriptor.inc"
