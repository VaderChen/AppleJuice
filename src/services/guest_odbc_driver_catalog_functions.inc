/* 資料庫的資料表、欄位、索引、權限及程序由已連線的驅動查詢，結果沿用既有敘述游標。 */
typedef struct {
    StatementOp op;
    const char *name,*ansi,*unicode;
    unsigned count;
} CatalogFunction;
#define CATALOG_FUNCTION(name,op,count) static const CatalogFunction catalog_##name={op,#name,#name "A",#name "W",count};
CATALOG_FUNCTION(SQLColumnPrivileges,stmt_column_privileges,4)
CATALOG_FUNCTION(SQLColumns,stmt_column_names,4)
CATALOG_FUNCTION(SQLForeignKeys,stmt_foreign_keys,6)
CATALOG_FUNCTION(SQLPrimaryKeys,stmt_primary_keys,3)
CATALOG_FUNCTION(SQLProcedureColumns,stmt_procedure_columns,4)
CATALOG_FUNCTION(SQLProcedures,stmt_procedures,3)
CATALOG_FUNCTION(SQLSpecialColumns,stmt_special_columns,3)
CATALOG_FUNCTION(SQLStatistics,stmt_statistics,3)
CATALOG_FUNCTION(SQLTablePrivileges,stmt_table_privileges,3)
CATALOG_FUNCTION(SQLTables,stmt_tables,4)
#undef CATALOG_FUNCTION

static const DmError column_kind={L"HY097",L"S1097",L"[AppleJuice][ODBC Driver Manager] Column type out of range"};
static const DmError scope_kind={L"HY098",L"S1098",L"[AppleJuice][ODBC Driver Manager] Scope type out of range"};
static const DmError nullable_kind={L"HY099",L"S1099",L"[AppleJuice][ODBC Driver Manager] Nullable type out of range"};
static const DmError unique_kind={L"HY100",L"S1100",L"[AppleJuice][ODBC Driver Manager] Uniqueness option out of range"};
static const DmError accuracy_kind={L"HY101",L"S1101",L"[AppleJuice][ODBC Driver Manager] Accuracy option out of range"};
static const DmError invalid_sql_type={L"HY004",L"S1004",L"[AppleJuice][ODBC Driver Manager] Invalid SQL data type"};
static const DmError *catalog_options(StatementOp op,const void *const *names,
                                      SQLUSMALLINT kind,SQLUSMALLINT option,SQLUSMALLINT flag){
    if((op==stmt_primary_keys || op==stmt_statistics || op==stmt_special_columns || op==stmt_column_privileges) && !names[2])
        return &null_argument;
    if(op==stmt_foreign_keys && !names[2] && !names[5])return &null_argument;
    if(op==stmt_special_columns){
        if(kind!=SQL_BEST_ROWID && kind!=SQL_ROWVER)return &column_kind;
        if(option>SQL_SCOPE_SESSION)return &scope_kind;
        if(flag!=SQL_NO_NULLS && flag!=SQL_NULLABLE)return &nullable_kind;
    }
    if(op==stmt_statistics){
        if(option!=SQL_INDEX_UNIQUE && option!=SQL_INDEX_ALL)return &unique_kind;
        if(flag!=SQL_QUICK && flag!=SQL_ENSURE)return &accuracy_kind;
    }
    return NULL;
}
static SQLRETURN catalog_query(SQLHSTMT id,BOOL wide,const CatalogFunction *api,const void *const *names,
                               const SQLINTEGER *lengths,SQLUSMALLINT kind,SQLUSMALLINT option,SQLUSMALLINT flag){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,api->op,&s);
    if(rc!=SQL_SUCCESS)return rc;
    const DmError *error=catalog_options(api->op,names,kind,option,flag);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    BOOL driver_wide=wide;
    FARPROC entry=text_proc(s->binding->library,&driver_wide,api->name,api->ansi,api->unicode);
    if(!entry)return finish_statement(s,SQL_ERROR,&no_function,FALSE);
    DriverText local[6],*arg=local;
    error=statement_inputs(s,wide,driver_wide,api->count,names,lengths,INT16_MAX,&arg);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    /* A/W 的指標 ABI 相同，轉碼後按每個函式的 Windows 原型傳入長度和數值。 */
#define CATALOG_ARG(i) arg[i].data,(SQLSMALLINT)arg[i].length
#define CATALOG_FN(name) ((__typeof__(&name))(uintptr_t)entry)
    if(api->op==stmt_special_columns)
        rc=CATALOG_FN(SQLSpecialColumns)(s->raw,kind,CATALOG_ARG(0),CATALOG_ARG(1),CATALOG_ARG(2),option,flag);
    else if(api->op==stmt_statistics)
        rc=CATALOG_FN(SQLStatistics)(s->raw,CATALOG_ARG(0),CATALOG_ARG(1),CATALOG_ARG(2),option,flag);
    else if(api->count==6)
        rc=CATALOG_FN(SQLForeignKeys)(s->raw,CATALOG_ARG(0),CATALOG_ARG(1),CATALOG_ARG(2),CATALOG_ARG(3),CATALOG_ARG(4),CATALOG_ARG(5));
    else if(api->count==4)
        rc=CATALOG_FN(SQLTables)(s->raw,CATALOG_ARG(0),CATALOG_ARG(1),CATALOG_ARG(2),CATALOG_ARG(3));
    else rc=CATALOG_FN(SQLPrimaryKeys)(s->raw,CATALOG_ARG(0),CATALOG_ARG(1),CATALOG_ARG(2));
#undef CATALOG_FN
#undef CATALOG_ARG
    return finish_statement(s,rc,NULL,FALSE);
}
/* 舊版日期、時間、時間戳記的 SQL 型別代碼依應用程式與驅動版本轉換。 */
static const DmError *driver_sql_type(DmHandle *s,SQLSMALLINT *type){
    if(*type>=SQL_DATE && *type<=SQL_TIMESTAMP){
        if(s->binding->modern)*type+=(SQL_TYPE_DATE-SQL_DATE);
    }else if(*type>=SQL_TYPE_DATE && *type<=SQL_TYPE_TIMESTAMP){
        if(s->version==SQL_OV_ODBC2)return &invalid_sql_type;
        if(!s->binding->modern)*type-=(SQL_TYPE_DATE-SQL_DATE);
    }
    return NULL;
}
static SQLRETURN catalog_types(SQLHSTMT id,BOOL wide,SQLSMALLINT type){
    DmHandle *s=NULL;SQLRETURN rc=begin_statement(id,stmt_type_info,&s);
    if(rc!=SQL_SUCCESS)return rc;
    const DmError *error=driver_sql_type(s,&type);
    if(error)return finish_statement(s,SQL_ERROR,error,FALSE);
    __typeof__(&SQLGetTypeInfo) get=(__typeof__(&SQLGetTypeInfo))(uintptr_t)text_proc(s->binding->library,&wide,
                                                   "SQLGetTypeInfo","SQLGetTypeInfoA","SQLGetTypeInfoW");
    return finish_statement(s,get?get(s->raw,type):SQL_ERROR,get?NULL:&no_function,FALSE);
}

#define CAT_NAMES3(T) T *catalog,SQLSMALLINT nc,T *schema,SQLSMALLINT ns,T *table,SQLSMALLINT nt
#define CAT_INPUT3 (const void*[]){catalog,schema,table},(SQLINTEGER[]){nc,ns,nt}
#define CAT_THREE(name,S,T,W) \
SQLRETURN SQL_API aj_##name##S(SQLHSTMT id,CAT_NAMES3(T)){ \
    return catalog_query(id,W,&catalog_##name,CAT_INPUT3,0,0,0); \
}
#define CAT_FOUR(name,S,T,W) \
SQLRETURN SQL_API aj_##name##S(SQLHSTMT id,CAT_NAMES3(T),T *fourth,SQLSMALLINT nf){ \
    return catalog_query(id,W,&catalog_##name,(const void*[]){catalog,schema,table,fourth},(SQLINTEGER[]){nc,ns,nt,nf},0,0,0); \
}
#define CATALOG_VARIANTS(S,T,W) \
CAT_THREE(SQLPrimaryKeys,S,T,W) CAT_THREE(SQLProcedures,S,T,W) CAT_THREE(SQLTablePrivileges,S,T,W) \
CAT_FOUR(SQLTables,S,T,W) CAT_FOUR(SQLColumns,S,T,W) CAT_FOUR(SQLColumnPrivileges,S,T,W) CAT_FOUR(SQLProcedureColumns,S,T,W) \
SQLRETURN SQL_API aj_SQLForeignKeys##S(SQLHSTMT id,CAT_NAMES3(T),T *fc,SQLSMALLINT nfc,T *fs,SQLSMALLINT nfs,T *ft,SQLSMALLINT nft){ \
    return catalog_query(id,W,&catalog_SQLForeignKeys,(const void*[]){catalog,schema,table,fc,fs,ft},(SQLINTEGER[]){nc,ns,nt,nfc,nfs,nft},0,0,0); \
} \
SQLRETURN SQL_API aj_SQLSpecialColumns##S(SQLHSTMT id,SQLUSMALLINT kind,CAT_NAMES3(T),SQLUSMALLINT scope,SQLUSMALLINT nullable){ \
    return catalog_query(id,W,&catalog_SQLSpecialColumns,CAT_INPUT3,kind,scope,nullable); \
} \
SQLRETURN SQL_API aj_SQLStatistics##S(SQLHSTMT id,CAT_NAMES3(T),SQLUSMALLINT unique,SQLUSMALLINT accuracy){ \
    return catalog_query(id,W,&catalog_SQLStatistics,CAT_INPUT3,0,unique,accuracy); \
} \
SQLRETURN SQL_API aj_SQLGetTypeInfo##S(SQLHSTMT id,SQLSMALLINT type){return catalog_types(id,W,type);}
CATALOG_VARIANTS(,SQLCHAR,FALSE)
CATALOG_VARIANTS(A,SQLCHAR,FALSE)
CATALOG_VARIANTS(W,SQLWCHAR,TRUE)
#undef CATALOG_VARIANTS
#undef CAT_FOUR
#undef CAT_THREE
#undef CAT_INPUT3
#undef CAT_NAMES3
