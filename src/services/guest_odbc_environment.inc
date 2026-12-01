static const DmError invalid_value={L"HY024",L"S1009",L"[AppleJuice][ODBC Driver Manager] Invalid attribute value"};
SQLRETURN SQL_API aj_SQLGetEnvAttr(SQLHENV id,SQLINTEGER attr,SQLPOINTER out,SQLINTEGER capacity,SQLINTEGER *size){
    (void)capacity;
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *e=find_handle(SQL_HANDLE_ENV,id);
    SQLRETURN rc=SQL_INVALID_HANDLE;
    if(e || (!id && attr==SQL_ATTR_CONNECTION_POOLING)){
        const DmError *error=NULL;
        SQLUINTEGER value=0;
        if(e && !e->version)error=&sequence;
        else switch(attr){
        case SQL_ATTR_CONNECTION_POOLING:value=e?e->pool_mode:process_pool_mode;break;
        case SQL_ATTR_CP_MATCH:value=e->pool_match;break;
        case SQL_ATTR_ODBC_VERSION:value=e->version;break;
        case SQL_ATTR_OUTPUT_NTS:value=SQL_TRUE;break;
        default:error=&invalid_option;break;
        }
        if(!error){if(out)*(SQLUINTEGER*)out=value;if(size)*size=sizeof(value);}
        rc=error?SQL_ERROR:SQL_SUCCESS;
        if(e)recorded(e,rc,error,0);
    }
    ReleaseSRWLockExclusive(&handles_lock);return rc;
}
SQLRETURN SQL_API aj_SQLSetEnvAttr(SQLHENV id,SQLINTEGER attr,SQLPOINTER setting,SQLINTEGER length){
    (void)length;
    const SQLUINTEGER value=(SQLUINTEGER)(uintptr_t)setting;
    AcquireSRWLockExclusive(&handles_lock);
    DmHandle *e=find_handle(SQL_HANDLE_ENV,id);
    SQLRETURN rc=SQL_INVALID_HANDLE;
    if(e || (!id && attr==SQL_ATTR_CONNECTION_POOLING)){
        const DmError *error=NULL;
        if(e && (e->busy || e->children || (!e->version && attr!=SQL_ATTR_ODBC_VERSION)))error=&sequence;
        else switch(attr){
        case SQL_ATTR_CONNECTION_POOLING:
            if(value>SQL_CP_DRIVER_AWARE)error=&invalid_value;
            else if(e)e->pool_mode=value;
            else process_pool_mode=value;
            break;
        case SQL_ATTR_CP_MATCH:
            if(value>SQL_CP_RELAXED_MATCH)error=&invalid_value;
            else e->pool_match=value;
            break;
        case SQL_ATTR_ODBC_VERSION:
            if(value!=SQL_OV_ODBC2 && value!=SQL_OV_ODBC3 && value!=SQL_OV_ODBC3_80)error=&invalid_value;
            else e->version=value;
            break;
        case SQL_ATTR_OUTPUT_NTS:
            if(value!=SQL_TRUE)error=value==SQL_FALSE?&optional_feature:&invalid_value;
            break;
        default:error=&invalid_option;break;
        }
        rc=error?SQL_ERROR:SQL_SUCCESS;
        if(e)recorded(e,rc,error,0);
    }
    ReleaseSRWLockExclusive(&handles_lock);
    if(rc==SQL_SUCCESS && e && attr!=SQL_ATTR_OUTPUT_NTS)purge_idle_connections();
    return rc;
}
