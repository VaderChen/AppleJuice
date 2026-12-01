DECLSPEC_IMPORT int WINAPI QuerySqlLibrary(unsigned,int,const char *,char *,unsigned);
DECLSPEC_IMPORT void WINAPI RandomSqlBytes(int,void *);

/* sqlite3_version 是匯出的陣列。兩個 ABI 的查詢入口與資料匯出共享它。 */
/* 初始化後把專用 PE 區段設為唯讀，不影響同一映像的鎖與可寫資料。 */
#define SQL_LIBRARY_INFO __attribute__((section(".sqlinfo")))
char sqlite3_version[64] SQL_LIBRARY_INFO;
static char sql_source_id[128] SQL_LIBRARY_INFO;
static int sql_version_number SQL_LIBRARY_INFO;
typedef struct SqlConstant {
    struct SqlConstant *next;
    char text[];
} SqlConstant;
static SRWLOCK sql_constant_lock=SRWLOCK_INIT;
static SqlConstant *sql_constants;

static BOOL sql_init_library(void) {
    const int v=QuerySqlLibrary(SqlLibraryVersion,0,NULL,sqlite3_version,sizeof sqlite3_version);
    const int s=QuerySqlLibrary(SqlLibrarySource,0,NULL,sql_source_id,sizeof sql_source_id);
    sql_version_number=QuerySqlLibrary(SqlLibraryVersionNumber,0,NULL,NULL,0);
    if(v<=0 || (unsigned)v>sizeof sqlite3_version || s<=0 || (unsigned)s>sizeof sql_source_id || sql_version_number<=0)
        return FALSE;
    DWORD previous;
    return VirtualProtect(sqlite3_version,sizeof sqlite3_version,PAGE_READONLY,&previous);
}
static void sql_free_constants(void) {
    while(sql_constants){
        SqlConstant *next=sql_constants->next;
        HeapFree(GetProcessHeap(),0,sql_constants);
        sql_constants=next;
    }
}
static const char *sql_constant(unsigned kind,int index) {
    char small[160],*value=small;
    int count=QuerySqlLibrary(kind,index,NULL,small,sizeof small);
    if(count<=0)return NULL;
    if((unsigned)count>sizeof small){
        value=HeapAlloc(GetProcessHeap(),0,(SIZE_T)count);
        if(!value)return NULL;
        if(QuerySqlLibrary(kind,index,NULL,value,(unsigned)count)!=count){
            HeapFree(GetProcessHeap(),0,value);return NULL;
        }
    }
    AcquireSRWLockExclusive(&sql_constant_lock);
    SqlConstant *entry=sql_constants;
    for(;entry;entry=entry->next){
        const char *a=value,*b=entry->text;
        while(*a && *a==*b){++a;++b;}
        if(*a==*b)break;
    }
    if(!entry){
        entry=HeapAlloc(GetProcessHeap(),0,sizeof(*entry)+(unsigned)count);
        if(entry){
            for(int i=0;i<count;++i)entry->text[i]=value[i];
            entry->next=sql_constants;sql_constants=entry;
        }
    }
    ReleaseSRWLockExclusive(&sql_constant_lock);
    if(value!=small)HeapFree(GetProcessHeap(),0,value);
    return entry?entry->text:NULL;
}
const char *SQLCALL sqlite3_libversion(void){return sqlite3_version;}
int SQLCALL sqlite3_libversion_number(void){return sql_version_number;}
const char *SQLCALL sqlite3_sourceid(void){return sql_source_id;}
const char *SQLCALL sqlite3_errstr(int code){return sql_constant(SqlLibraryError,code);}
const char *SQLCALL sqlite3_compileoption_get(int index){return sql_constant(SqlLibraryOption,index);}
int SQLCALL sqlite3_compileoption_used(const char *name){return QuerySqlLibrary(SqlLibraryUsesOption,0,name,NULL,0);}
void SQLCALL sqlite3_randomness(int count,void *out){RandomSqlBytes(count,out);}
int SQLCALL sqlite3_sleep(int milliseconds){
    if(milliseconds<=0)return 0;
    Sleep((DWORD)milliseconds);
    return milliseconds;
}
