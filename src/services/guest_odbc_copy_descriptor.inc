/* 同一驅動可複製私有欄位。跨驅動則只搬移來源可讀且目的可寫的 ODBC 欄位。 */
enum {app_desc=1,imp_row=2,imp_param=4,all_desc=7};
static unsigned desc_class(const DmHandle *h){
    return h->descriptor_attr==SQL_ATTR_IMP_ROW_DESC?imp_row:h->descriptor_attr==SQL_ATTR_IMP_PARAM_DESC?imp_param:app_desc;
}
typedef struct {
    DmHandle *src,*dst;
    BOOL read_wide,write_wide,warned;
    GetDescFieldFn get;
    SetDescFieldFn set;
    const DmError *error;
    DriverDiagnostics diagnostics;
} DescriptorCopy;
static BOOL copy_status(DescriptorCopy *c,DmHandle *h,SQLRETURN rc){
    if(warning_or_error(rc))collect_driver_diagnostics(h->binding,SQL_HANDLE_DESC,h->raw,h->parent->raw,&c->diagnostics);
    if(rc==SQL_SUCCESS_WITH_INFO)c->warned=TRUE;
    if(!SQL_SUCCEEDED(rc) && !c->diagnostics.count && !c->error)c->error=&driver_error;
    return SQL_SUCCEEDED(rc);
}
static BOOL copy_get(DescriptorCopy *c,SQLSMALLINT rec,SQLSMALLINT f,void *out){
    if(parameter_descriptor_field(c->src,rec,f,out,NULL))return TRUE;
    return copy_status(c,c->src,c->get(c->src->raw,rec,f,out,0,NULL));
}
static BOOL copy_set(DescriptorCopy *c,SQLSMALLINT rec,SQLSMALLINT f,void *value,SQLINTEGER len){
    SQLSMALLINT type;
    if(!c->dst->binding->unicode && (f==SQL_DESC_TYPE || f==SQL_DESC_CONCISE_TYPE) &&
       (intptr_t)value==SQL_C_WCHAR && parameter_descriptor_field(c->src,rec,f,&type,NULL))
        value=(void*)(intptr_t)SQL_C_CHAR;
    return copy_status(c,c->dst,c->set(c->dst->raw,rec,f,value,len));
}
enum FieldWidth {small_field,int_field,len_field,pointer_field};
typedef struct {SQLSMALLINT field;unsigned read,write;enum FieldWidth width;} CopyField;
static BOOL copy_scalar(DescriptorCopy *c,SQLSMALLINT rec,const CopyField *f){
    union {SQLSMALLINT s;SQLINTEGER i;SQLLEN len;void *p;} v={0};
    if(!copy_get(c,rec,f->field,&v))return FALSE;
    void *arg;
    switch(f->width){
    case small_field:arg=(void*)(intptr_t)v.s;break;
    case int_field:arg=(void*)(intptr_t)v.i;break;
    case len_field:arg=(void*)(intptr_t)v.len;break;
    default:arg=v.p;break;
    }
    return copy_set(c,rec,f->field,arg,0);
}
static BOOL copy_name(DescriptorCopy *c,SQLSMALLINT rec){
    SQLSMALLINT named=SQL_UNNAMED;
    if(!copy_get(c,rec,SQL_DESC_UNNAMED,&named))return FALSE;
    if(named==SQL_UNNAMED)return copy_set(c,rec,SQL_DESC_UNNAMED,(void*)(uintptr_t)SQL_UNNAMED,0);
    DriverText utf={0},native={0};
    SQLRETURN rc=read_field_text((TextField){c->src->raw,SQL_DESC_NAME,rec,c->get,NULL},c->read_wide,&utf,&c->error);
    BOOL ok=copy_status(c,c->src,rc);
    if(ok){
        c->error=convert_driver_text(TRUE,c->write_wide,utf.data,utf.length,INT32_MAX/(c->write_wide?2:1),&native);
        ok=!c->error && copy_set(c,rec,SQL_DESC_NAME,native.data,native.length*(c->write_wide?2:1));
    }
    free_text(&native);free_text(&utf);return ok;
}
static BOOL transfer_record(DescriptorCopy *c,SQLSMALLINT rec,unsigned source,unsigned target){
    SQLSMALLINT type;
    if(!copy_get(c,rec,SQL_DESC_TYPE,&type) || !copy_set(c,rec,SQL_DESC_TYPE,(void*)(intptr_t)type,0))return FALSE;
    static const CopyField fields[]={
        {SQL_DESC_DATETIME_INTERVAL_CODE,all_desc,all_desc,small_field},
        {SQL_DESC_DATETIME_INTERVAL_PRECISION,all_desc,all_desc,int_field},
        {SQL_DESC_LENGTH,all_desc,all_desc,len_field},{SQL_DESC_OCTET_LENGTH,all_desc,all_desc,len_field},
        {SQL_DESC_NUM_PREC_RADIX,all_desc,all_desc,int_field},{SQL_DESC_PRECISION,all_desc,all_desc,small_field},
        {SQL_DESC_SCALE,all_desc,all_desc,small_field},{SQL_DESC_PARAMETER_TYPE,imp_param,imp_param,small_field},
        {SQL_DESC_INDICATOR_PTR,app_desc,app_desc,pointer_field},{SQL_DESC_OCTET_LENGTH_PTR,app_desc,app_desc,pointer_field}
    };
    for(unsigned i=0;i<sizeof(fields)/sizeof(*fields);++i){
        const CopyField *f=&fields[i];if(!(f->read&source) || !(f->write&target))continue;
        if(f->field==SQL_DESC_DATETIME_INTERVAL_CODE && type!=SQL_DATETIME && type!=SQL_INTERVAL)continue;
        if(f->field==SQL_DESC_DATETIME_INTERVAL_PRECISION && type!=SQL_INTERVAL)continue;
        if(!copy_scalar(c,rec,f))return FALSE;
    }
    if(target==imp_param && source!=app_desc && !copy_name(c,rec))return FALSE;
    /* DATA_PTR 觸發一致性檢查，必須最後才設定。 */
    void *data=NULL;
    if(source==app_desc && !copy_get(c,rec,SQL_DESC_DATA_PTR,&data))return FALSE;
    return copy_set(c,rec,SQL_DESC_DATA_PTR,data,0);
}
static SQLRETURN transfer_descriptor(DescriptorCopy *c){
    c->read_wide=c->write_wide=TRUE;
    c->get=desc_get_proc(c->src,&c->read_wide);c->set=desc_set_proc(c->dst,&c->write_wide);
    if(!c->get || !c->set){c->error=&no_function;return SQL_ERROR;}
    unsigned source=desc_class(c->src),target=desc_class(c->dst);
    static const CopyField header[]={
        {SQL_DESC_ARRAY_SIZE,app_desc,app_desc,len_field},{SQL_DESC_ARRAY_STATUS_PTR,all_desc,all_desc,pointer_field},
        {SQL_DESC_BIND_OFFSET_PTR,app_desc,app_desc,pointer_field},{SQL_DESC_BIND_TYPE,app_desc,app_desc,len_field},
        {SQL_DESC_ROWS_PROCESSED_PTR,imp_param|imp_row,imp_param,pointer_field}
    };
    SQLSMALLINT records=0;
    if(!copy_get(c,0,SQL_DESC_COUNT,&records) || !copy_set(c,0,SQL_DESC_COUNT,(void*)(intptr_t)records,0))return SQL_ERROR;
    for(unsigned i=0;i<sizeof(header)/sizeof(*header);++i)
        if((header[i].read&source) && (header[i].write&target) && !copy_scalar(c,0,&header[i]))return SQL_ERROR;
    int first=c->src->bookmark_record && target==app_desc?0:1;
    for(int rec=first;rec<=records;++rec)if(!transfer_record(c,(SQLSMALLINT)rec,source,target))return SQL_ERROR;
    return c->warned?SQL_SUCCESS_WITH_INFO:SQL_SUCCESS;
}
SQLRETURN SQL_API aj_SQLCopyDesc(SQLHDESC source,SQLHDESC target){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *src=find_handle(SQL_HANDLE_DESC,source),*dst=find_handle(SQL_HANDLE_DESC,target);
    if(!src || !dst){ReleaseSRWLockExclusive(&handles_lock);return SQL_INVALID_HANDLE;}
    const DmError *error=!available_descriptor(src) || !available_descriptor(dst)?&sequence:desc_class(dst)==imp_row?&readonly_ird:NULL;
    if(error){recorded(dst,SQL_ERROR,error,0);ReleaseSRWLockExclusive(&handles_lock);return SQL_ERROR;}
    pin_descriptor(dst);if(src!=dst)pin_descriptor(src);
    BOOL native=src->binding->library==dst->binding->library;
    if(!native)recorded(src,SQL_SUCCESS,NULL,0);
    ReleaseSRWLockExclusive(&handles_lock);
    DescriptorCopy c={.src=src,.dst=dst};SQLRETURN rc;
    DmHandle *destination=descriptor_parameters(dst);struct WideParameter *snapshot=NULL;
    if(src!=dst && destination && !dst->binding->unicode && !copy_parameter_records(src,native,&snapshot)){
        c.error=&no_memory;rc=SQL_ERROR;
    }else if(native){
        __typeof__(&SQLCopyDesc) copy=DM_PROC(src->binding->library,"SQLCopyDesc",__typeof__(&SQLCopyDesc));
        if(!copy){c.error=&no_function;rc=SQL_ERROR;}
        else{rc=copy(src->raw,dst->raw);copy_status(&c,dst,rc);}
    }else rc=transfer_descriptor(&c);
    AcquireSRWLockExclusive(&handles_lock);
    if(src!=dst && destination && SQL_SUCCEEDED(rc)){
        struct WideParameter *previous=destination->wide_params;destination->wide_params=snapshot;snapshot=previous;
    }
    free_parameter_records(snapshot);
    if(SQL_SUCCEEDED(rc))dst->bookmark_record=src->bookmark_record;
    recorded(dst,rc,c.error,0);dst->driver_diagnostics=c.diagnostics;
    if(src!=dst)unpin_descriptor(src);
    unpin_descriptor(dst);ReleaseSRWLockExclusive(&handles_lock);return rc;
}
