static SQLRETURN invalid_alloc_type(SQLHANDLE id){
    AcquireSRWLockExclusive(&handles_lock);
    SQLRETURN rc=SQL_INVALID_HANDLE;
    for(DmHandle *h=handles;h;h=h->next)if(h->id==id){rc=recorded(h,SQL_ERROR,&invalid_option,0);break;}
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
static SQLRETURN standard_alloc(BOOL standard,SQLSMALLINT type,SQLHANDLE parent,SQLHANDLE *out){
    switch(type){
    case SQL_HANDLE_ENV:
        if(parent)return SQL_INVALID_HANDLE;
        return alloc_environment(standard?SQL_OV_ODBC3:0,out);
    case SQL_HANDLE_DBC:return aj_SQLAllocConnect(parent,out);
    case SQL_HANDLE_STMT:case SQL_HANDLE_DESC:return alloc_driver_child(type,parent,out);
    default:if(out)*out=NULL;return invalid_alloc_type(parent);
    }
}
SQLRETURN SQL_API aj_SQLAllocHandle(SQLSMALLINT type,SQLHANDLE parent,SQLHANDLE *out){return standard_alloc(FALSE,type,parent,out);}
SQLRETURN SQL_API aj_SQLAllocHandleStd(SQLSMALLINT type,SQLHANDLE parent,SQLHANDLE *out){return standard_alloc(TRUE,type,parent,out);}

static SQLRETURN free_descriptor(SQLHDESC id){
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=find_handle(SQL_HANDLE_DESC,id);
    if(!h){ReleaseSRWLockExclusive(&handles_lock);return SQL_INVALID_HANDLE;}
    DmHandle *d=h->parent;
    if(h->descriptor_owner){
        recorded(h,SQL_ERROR,&implicit_descriptor,0);ReleaseSRWLockExclusive(&handles_lock);return SQL_ERROR;
    }
    if(h->busy || d->busy || d->connecting || d->active_calls || descriptor_in_use(h,NULL)){
        recorded(h,SQL_ERROR,&sequence,0);ReleaseSRWLockExclusive(&handles_lock);return SQL_ERROR;
    }
    h->busy=TRUE;++d->active_calls;
    ReleaseSRWLockExclusive(&handles_lock);
    SQLRETURN rc=free_driver_child(h->binding,SQL_HANDLE_DESC,h->raw);
    DriverDiagnostics diags={0};const DmError *error=NULL;
    if(!SQL_SUCCEEDED(rc) && warning_or_error(rc)){
        collect_driver_diagnostics(h->binding,SQL_HANDLE_DESC,h->raw,d->raw,&diags);
        if(!diags.count)error=&driver_error;
    }
    AcquireSRWLockExclusive(&handles_lock);
    --d->active_calls;
    if(SQL_SUCCEEDED(rc)){
        for(DmHandle *s=handles;s;s=s->next)if(s->type==SQL_HANDLE_STMT && s->parent==d)
            for(unsigned i=0;i<2;++i)if(s->statement_desc[i]==h)s->statement_desc[i]=NULL;
        unlink_handle(h);
    }
    else{recorded(h,rc,error,0);h->driver_diagnostics=diags;h->busy=FALSE;}
    ReleaseSRWLockExclusive(&handles_lock);
    if(SQL_SUCCEEDED(rc))dispose(h);
    return rc;
}
SQLRETURN SQL_API aj_SQLFreeHandle(SQLSMALLINT type,SQLHANDLE id){
    switch(type){
    case SQL_HANDLE_ENV:return aj_SQLFreeEnv(id);
    case SQL_HANDLE_DBC:return aj_SQLFreeConnect(id);
    case SQL_HANDLE_STMT:return aj_SQLFreeStmt(id,SQL_DROP);
    case SQL_HANDLE_DESC:return free_descriptor(id);
    default:return SQL_INVALID_HANDLE;
    }
}
