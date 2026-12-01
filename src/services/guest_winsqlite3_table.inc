/* get_table 的儲存空間屬於客體。每次執行 SQL 一次，回呼逐列保存值與 NULL。 */
typedef struct {
    size_t used;
    char *cells[];
} SqlTable;
typedef struct {
    SqlTable *table;
    size_t capacity;
    int rows,columns,error;
} SqlTableRows;

void SQLCALL sqlite3_free_table(char **cells){
    if(!cells)return;
    SqlTable *table=(SqlTable *)((char *)cells - offsetof(SqlTable,cells));
    for(size_t i=0;i<table->used;++i)sqlite3_free(table->cells[i]);
    sqlite3_free(table);
}

static int SQLCALL sql_table_row(void *context,int n,char **values,char **names){
    SqlTableRows *rows=context;
    if(rows->rows && rows->columns!=n){rows->error=1;return 1;}
    const unsigned copies=(rows->rows==0)+(values!=NULL);
    uint64_t needed=(uint64_t)rows->table->used+(uint64_t)(unsigned)n*copies;
    const size_t maximum=(INT32_MAX-sizeof(SqlTable))/sizeof(char *);
    if(needed>maximum || rows->rows==INT32_MAX){rows->error=7;return 1;}
    if(needed>rows->capacity){
        size_t capacity=(size_t)needed+rows->capacity/2;
        if(capacity>maximum)capacity=(size_t)needed;
        SqlTable *table=sqlite3_realloc64(rows->table,sizeof(*table)+capacity*sizeof(char *));
        if(!table){rows->error=7;return 1;}
        rows->table=table;rows->capacity=capacity;
    }
    for(unsigned group=0;group<copies;++group){
        char **source=!rows->rows && !group?names:values;
        for(int column=0;column<n;++column){
            char *copy=NULL;
            if(source[column]){
                copy=sqlite3_malloc64(sql_string_bytes(source[column]));
                if(!copy){rows->error=7;return 1;}
                sql_copy_string(copy,source[column]);
            }
            rows->table->cells[rows->table->used++]=copy;
        }
    }
    rows->columns=n;
    if(values)++rows->rows;
    return 0;
}

int SQLCALL sqlite3_get_table(SqlConnection *db,const char *sql,char ***result,int *row_count,
                              int *column_count,char **error){
    if(row_count)*row_count=0;
    if(column_count)*column_count=0;
    if(error)*error=NULL;
    if(!result)return 21;
    *result=NULL;
    if(!db)return 21;
    SqlTableRows rows={.table=sqlite3_malloc(sizeof(SqlTable))};
    if(!rows.table){sqlite3_set_errmsg(db,7,NULL);return 7;}
    rows.table->used=0;
    int rc=sqlite3_exec(db,sql,sql_table_row,&rows,error);
    if(rows.error){
        const char *message=rows.error==1?"sqlite3_get_table() called with two or more incompatible queries":NULL;
        if(error){
            sqlite3_free(*error);
            *error=message?sqlite3_mprintf("%s",message):NULL;
        }
        sqlite3_set_errmsg(db,rows.error,message);
        rc=rows.error;
    }
    if(rc){sqlite3_free_table(rows.table->cells);return rc;}
    if(row_count)*row_count=rows.rows;
    if(column_count)*column_count=rows.columns;
    *result=rows.table->cells;
    return 0;
}
