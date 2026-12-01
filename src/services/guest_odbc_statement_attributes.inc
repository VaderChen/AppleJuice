static BOOL descriptor_attribute(SQLINTEGER attr){return attr>=SQL_ATTR_APP_ROW_DESC && attr<=SQL_ATTR_IMP_PARAM_DESC;}
static BOOL old_statement_option(SQLINTEGER attr){
    return (attr>=SQL_QUERY_TIMEOUT && attr<=SQL_ROW_NUMBER) || (attr>=1000 && attr<10000) ||
           (attr>=SQL_DRIVER_STMT_ATTR_BASE && attr<=UINT16_MAX);
}
static SQLRETURN read_statement_descriptor(DmHandle *s,SQLINTEGER attr,SQLPOINTER out,SQLINTEGER *size,
                                           __typeof__(&SQLGetStmtAttr) get){
    SQLHANDLE raw=NULL;
    SQLRETURN driver_rc=get(s->raw,attr,&raw,sizeof(raw),NULL);
    if(!SQL_SUCCEEDED(driver_rc))return finish_statement(s,driver_rc,NULL,FALSE);
    if(!raw)return finish_statement(s,SQL_ERROR,&driver_error,FALSE);
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *h=handles;
    while(h && !(h->type==SQL_HANDLE_DESC && h->parent==s->parent && h->raw==raw))h=h->next;
    if(!h){
        h=new_handle(SQL_HANDLE_DESC,s->parent);
        if(h){h->raw=raw;h->binding=s->binding;h->descriptor_owner=s;h->descriptor_attr=attr;}
    }
    if(h){
        s->statement_desc[attr-SQL_ATTR_APP_ROW_DESC]=h;
        if(out)*(SQLHDESC*)out=h->id;
        if(size)*size=sizeof(SQLHDESC);
    }
    ReleaseSRWLockExclusive(&handles_lock);
    return finish_driver_statement(s,driver_rc,h?driver_rc:SQL_ERROR,h?NULL:&no_memory,FALSE);
}
static SQLRETURN write_statement_descriptor(DmHandle *s,SQLINTEGER attr,SQLPOINTER value,
                                            __typeof__(&SQLSetStmtAttr) set){
    const DmError *error=NULL;SQLHANDLE raw=NULL;DmHandle *h=NULL;
    AcquireSRWLockExclusive(&handles_lock);
    if(attr==SQL_ATTR_IMP_ROW_DESC || attr==SQL_ATTR_IMP_PARAM_DESC)error=&implicit_descriptor;
    else if(value){
        h=find_handle(SQL_HANDLE_DESC,value);
        if(!h)error=&invalid_value;
        else if(h->descriptor_owner && (h->descriptor_owner!=s || h->descriptor_attr!=attr))error=&implicit_descriptor;
        else if(h->parent!=s->parent)error=&invalid_value;
        else if(h->busy || descriptor_in_use(h,s))error=&sequence;
        if(!error){raw=h->raw;pin_descriptor(h);}
    }
    ReleaseSRWLockExclusive(&handles_lock);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    SQLRETURN rc=set(s->raw,attr,raw,0);
    AcquireSRWLockExclusive(&handles_lock);
    if(SQL_SUCCEEDED(rc))s->statement_desc[attr-SQL_ATTR_APP_ROW_DESC]=h;
    if(h)unpin_descriptor(h);
    ReleaseSRWLockExclusive(&handles_lock);
    return finish_statement(s,rc,NULL,FALSE);
}
static SQLRETURN legacy_get_statement_attr(DmHandle *s,SQLINTEGER attr,void *out,SQLINTEGER cap,SQLINTEGER *size,BOOL option,BOOL wide){
    uintptr_t value=0;
    if(attr==SQL_ATTR_FETCH_BOOKMARK_PTR)value=(uintptr_t)s->fetch_bookmark;
    else if(attr==SQL_ATTR_ROW_STATUS_PTR)value=(uintptr_t)s->row_status;
    else if(attr==SQL_ATTR_ROWS_FETCHED_PTR)value=(uintptr_t)(s->rows_fetched?s->rows_fetched:&s->legacy_row_count);
    else if(attr==SQL_ATTR_PARAMS_PROCESSED_PTR)value=(uintptr_t)(s->params_processed?s->params_processed:&s->legacy_param_count);
    else if(attr==SQL_ATTR_PARAMSET_SIZE)value=s->legacy_paramset;
    else{
        if(attr==SQL_ATTR_ROW_ARRAY_SIZE)attr=SQL_ROWSET_SIZE;
        if(!old_statement_option(attr) || (!option && attr==SQL_ATTR_ROW_BIND_TYPE))return finish_statement(s,SQL_ERROR,&invalid_option,FALSE);
        __typeof__(&SQLGetStmtOption) get=DM_PROC(s->binding->library,"SQLGetStmtOption",__typeof__(&SQLGetStmtOption));
        if(!get)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
        if(!option && private_text(attr,1000,cap)){
            if(wide && cap>=0 && (cap&1))return finish_statement(s,SQL_ERROR,&bad_length,FALSE);
            char buffer[SQL_MAX_OPTION_STRING_LENGTH];buffer[0]=0;
            SQLRETURN raw=get(s->raw,(SQLUSMALLINT)attr,buffer),rc=raw;
            const DmError *error=NULL;
            if(SQL_SUCCEEDED(raw)){
                buffer[sizeof(buffer)-1]=0;DriverText utf={0};error=convert_driver_text(FALSE,TRUE,buffer,SQL_NTS,INT32_MAX,&utf);
                if(error)rc=SQL_ERROR;
                else{
                    DWORD unit=wide?2:1,room=cap==SQL_NTS?INT32_MAX:(DWORD)cap;
                    DWORD bytes=copy_text(wide,out,room/unit,utf.data)*unit;
                    if(size)*size=(SQLINTEGER)bytes;
                    if(out && bytes+unit>room){error=&truncated;rc=SQL_SUCCESS_WITH_INFO;}
                }
                free_text(&utf);
            }
            return finish_driver_statement(s,raw,rc,error,FALSE);
        }
        if(!out && attr>=1000)return finish_statement(s,SQL_ERROR,&null_argument,FALSE);
        return finish_statement(s,get(s->raw,(SQLUSMALLINT)attr,out?out:&value),NULL,FALSE);
    }
    if(out)*(SQLULEN*)out=(SQLULEN)value;
    if(size)*size=sizeof(SQLULEN);
    return finish_statement(s,SQL_SUCCESS,NULL,FALSE);
}
static SQLRETURN legacy_param_array(DmHandle *s,SQLULEN count,SQLULEN *processed){
    if(!count)return finish_statement(s,SQL_ERROR,&invalid_value,FALSE);
    __typeof__(&SQLParamOptions) set=DM_PROC(s->binding->library,"SQLParamOptions",__typeof__(&SQLParamOptions));
    SQLRETURN rc;
    if(set)rc=set(s->raw,count,processed?processed:&s->legacy_param_count);
    else if(count==1)rc=SQL_SUCCESS;
    else return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    if(SQL_SUCCEEDED(rc)){s->legacy_paramset=count;s->params_processed=processed;}
    return finish_statement(s,rc,NULL,FALSE);
}
static SQLRETURN legacy_set_statement_attr(DmHandle *s,SQLINTEGER attr,void *value,SQLINTEGER bytes,BOOL option,BOOL wide){
    if(attr==SQL_ATTR_FETCH_BOOKMARK_PTR)s->fetch_bookmark=value;
    else if(attr==SQL_ATTR_ROW_STATUS_PTR){
        s->row_status=value;
        if(s->fetch_mode==fetch_regular)s->row_status_changed=TRUE;
    }
    else if(attr==SQL_ATTR_ROWS_FETCHED_PTR)s->rows_fetched=value;
    else if(attr==SQL_ATTR_PARAMSET_SIZE)return legacy_param_array(s,(SQLULEN)(uintptr_t)value,s->params_processed);
    else if(attr==SQL_ATTR_PARAMS_PROCESSED_PTR)return legacy_param_array(s,s->legacy_paramset,value);
    else{
        if(attr==SQL_ATTR_ROW_ARRAY_SIZE){
            if((uintptr_t)value>1 && !GetProcAddress(s->binding->library,"SQLExtendedFetch"))
                return finish_statement(s,SQL_ERROR,&optional_feature,FALSE);
            attr=SQL_ROWSET_SIZE;
        }
        if(!old_statement_option(attr) || (!option && attr==SQL_ATTR_ROW_BIND_TYPE))return finish_statement(s,SQL_ERROR,&invalid_option,FALSE);
        __typeof__(&SQLSetStmtOption) set=DM_PROC(s->binding->library,"SQLSetStmtOption",__typeof__(&SQLSetStmtOption));
        if(!set)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
        SQLULEN v=(SQLULEN)(uintptr_t)value;
        if(attr==SQL_ATTR_USE_BOOKMARKS && v==SQL_UB_VARIABLE)v=SQL_UB_ON;
        if(!option && private_text(attr,1000,bytes)){
            if(!value)return finish_statement(s,SQL_ERROR,&null_argument,FALSE);
            if(wide && bytes>=0 && (bytes&1))return finish_statement(s,SQL_ERROR,&bad_length,FALSE);
            DriverText text={0};const DmError *error=field_input(wide,FALSE,value,bytes,&text);
            if(!error && !text.owned && bytes>=0){
                text.data=allocate((SIZE_T)bytes+1);text.owned=TRUE;
                if(!text.data)error=&no_memory;
                else for(SQLINTEGER i=0;i<bytes;++i)((BYTE*)text.data)[i]=((BYTE*)value)[i];
            }
            SQLRETURN rc=error?SQL_ERROR:set(s->raw,(SQLUSMALLINT)attr,(SQLULEN)(uintptr_t)text.data);
            free_text(&text);return finish_statement(s,rc,error,FALSE);
        }
        return finish_statement(s,set(s->raw,(SQLUSMALLINT)attr,v),NULL,FALSE);
    }
    return finish_statement(s,SQL_SUCCESS,NULL,FALSE);
}
static SQLRETURN get_statement_attr(BOOL wide,BOOL option,SQLHSTMT id,SQLINTEGER attr,void *out,SQLINTEGER cap,SQLINTEGER *size){
    DmHandle *s=NULL;
    StatementOp op=attr==SQL_ATTR_PARAMS_PROCESSED_PTR?stmt_param_progress:stmt_get_attr;
    SQLRETURN rc=begin_statement(id,op,&s);if(rc!=SQL_SUCCESS)return rc;
    if(option && !out)return finish_statement(s,SQL_ERROR,&null_argument,FALSE);
    if(s->parent->client_cursors && (!option || old_statement_option(attr)) && cursor_attribute(s,FALSE,attr,out,size,&rc))return rc;
    if(!s->binding->modern)return legacy_get_statement_attr(s,attr,out,cap,size,option,wide);
    if(option && !old_statement_option(attr))return finish_statement(s,SQL_ERROR,&invalid_option,FALSE);
    BOOL driver_wide=wide;
    __typeof__(&SQLGetStmtAttr) get=(__typeof__(&SQLGetStmtAttr))(uintptr_t)text_proc(s->binding->library,&driver_wide,
                                         "SQLGetStmtAttr","SQLGetStmtAttrA","SQLGetStmtAttrW");
    if(!get)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    if(descriptor_attribute(attr))return read_statement_descriptor(s,attr,out,size,get);
    if(!option && private_text(attr,SQL_DRIVER_STMT_ATTR_BASE,cap)){
        if(wide && cap>=0 && (cap&1))return finish_statement(s,SQL_ERROR,&bad_length,FALSE);
        if(wide!=driver_wide){
            const DmError *error=NULL;SQLRETURN raw;
            rc=converted_field_text((TextField){s->raw,attr,0,NULL,get},driver_wide,wide,out,cap,size,&raw,&error);
            return finish_driver_statement(s,raw,rc,error,FALSE);
        }
    }
    return finish_statement(s,get(s->raw,attr,out,cap,size),NULL,FALSE);
}
static SQLRETURN set_statement_attr(BOOL wide,BOOL option,SQLHSTMT id,SQLINTEGER attr,void *value,SQLINTEGER bytes){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_set_attr,&s);if(rc!=SQL_SUCCESS)return rc;
    if(s->parent->client_cursors && (!option || old_statement_option(attr)) && cursor_attribute(s,TRUE,attr,value,NULL,&rc))return rc;
    if(!s->binding->modern)return legacy_set_statement_attr(s,attr,value,bytes,option,wide);
    if(option && !old_statement_option(attr))return finish_statement(s,SQL_ERROR,&invalid_option,FALSE);
    BOOL driver_wide=wide;
    __typeof__(&SQLSetStmtAttr) set=(__typeof__(&SQLSetStmtAttr))(uintptr_t)text_proc(s->binding->library,&driver_wide,
                                         "SQLSetStmtAttr","SQLSetStmtAttrA","SQLSetStmtAttrW");
    if(!set)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    if(descriptor_attribute(attr))return write_statement_descriptor(s,attr,value,set);
    if(!option && private_text(attr,SQL_DRIVER_STMT_ATTR_BASE,bytes)){
        if(!value)return finish_statement(s,SQL_ERROR,&null_argument,FALSE);
        if(wide && bytes>=0 && (bytes&1))return finish_statement(s,SQL_ERROR,&bad_length,FALSE);
        if(driver_wide!=wide){
            DriverText text={0};const DmError *error=field_input(wide,driver_wide,value,bytes,&text);
            rc=error?SQL_ERROR:set(s->raw,attr,text.data,text.length);free_text(&text);
            return finish_statement(s,rc,error,FALSE);
        }
    }
    return finish_statement(s,set(s->raw,attr,value,bytes),NULL,FALSE);
}
#define STMT_ATTR_VARIANTS(suffix,wide) \
SQLRETURN SQL_API aj_SQLGetStmtAttr##suffix(SQLHSTMT s,SQLINTEGER attr,SQLPOINTER out,SQLINTEGER cap,SQLINTEGER *size){ \
    return get_statement_attr(wide,FALSE,s,attr,out,cap,size); \
} \
SQLRETURN SQL_API aj_SQLSetStmtAttr##suffix(SQLHSTMT s,SQLINTEGER attr,SQLPOINTER value,SQLINTEGER bytes){ \
    return set_statement_attr(wide,FALSE,s,attr,value,bytes); \
}
STMT_ATTR_VARIANTS(,FALSE)
STMT_ATTR_VARIANTS(A,FALSE)
STMT_ATTR_VARIANTS(W,TRUE)
#undef STMT_ATTR_VARIANTS
SQLRETURN SQL_API aj_SQLGetStmtOption(SQLHSTMT s,SQLUSMALLINT opt,SQLPOINTER value){
    return get_statement_attr(FALSE,TRUE,s,opt,value,opt>=SQL_DRIVER_STMT_ATTR_BASE?SQL_MAX_OPTION_STRING_LENGTH:0,NULL);
}
SQLRETURN SQL_API aj_SQLSetStmtOption(SQLHSTMT s,SQLUSMALLINT opt,SQLULEN value){
    return set_statement_attr(FALSE,TRUE,s,opt,(void*)(uintptr_t)value,0);
}
