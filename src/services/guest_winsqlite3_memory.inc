/* SQLite 的配置器使用模組私有的 Windows heap。每個區塊開頭記錄可供呼叫端
   使用的容量；配置器的標頭不計入 sqlite3_msize 或 MEMORY_USED。 */
enum { SqlMemoryUsed=0, SqlMallocSize=5, SqlMallocCount=9, SqlStatusCount=10 };
static struct {
    HANDLE heap;
    int64_t current[SqlStatusCount],peak[SqlStatusCount];
    int64_t soft_limit,hard_limit;
} sql_memory;

static void sql_set_peak(unsigned op,int64_t value) {
    if (value>sql_memory.peak[op]) sql_memory.peak[op]=value;
}
static void sql_add_usage(unsigned op,int64_t delta) {
    sql_memory.current[op]+=delta;
    sql_set_peak(op,sql_memory.current[op]);
}

uint64_t SQLCALL sqlite3_msize(void *p) {
    return p?((const uint64_t *)p)[-1]:0;
}

void SQLCALL sqlite3_free(void *p) {
    if (!p) return;
    EnterCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    uint64_t *header=(uint64_t *)p-1;
    int64_t bytes=(int64_t)*header;
    if (HeapFree(sql_memory.heap,0,header)) {
        sql_add_usage(SqlMemoryUsed,-bytes);
        sql_add_usage(SqlMallocCount,-1);
    }
    LeaveCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
}

static void *sql_resize(void *p,uint64_t requested) {
    if (!requested) {sqlite3_free(p);return NULL;}
    if (requested>UINT64_C(0x7ffffeff)) return NULL;
    int64_t size=(int64_t)((requested+7)&~UINT64_C(7));
    int64_t old=(int64_t)sqlite3_msize(p);
    if (p && old==size) return p;

    EnterCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    sql_set_peak(SqlMallocSize,(int64_t)requested);
    int64_t growth=size-old;
    uint64_t *block=NULL;
    if (growth<=0 || !sql_memory.hard_limit ||
        sql_memory.current[SqlMemoryUsed]<sql_memory.hard_limit-growth) {
        if (!sql_memory.heap) sql_memory.heap=HeapCreate(0,0,0);
        if (sql_memory.heap) {
            size_t total=(size_t)size+sizeof(*block);
            block=p?HeapReAlloc(sql_memory.heap,0,(uint64_t *)p-1,total):
                    HeapAlloc(sql_memory.heap,0,total);
            if (block) {
                *block=(uint64_t)size;
                sql_add_usage(SqlMemoryUsed,growth);
                if (!p) sql_add_usage(SqlMallocCount,1);
            }
        }
    }
    LeaveCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    return block?block+1:NULL;
}

void *SQLCALL sqlite3_malloc(int n) {return n>0?sql_resize(NULL,(unsigned)n):NULL;}
void *SQLCALL sqlite3_malloc64(uint64_t n) {return sql_resize(NULL,n);}
void *SQLCALL sqlite3_realloc(void *p,int n) {return sql_resize(p,n>0?(unsigned)n:0);}
void *SQLCALL sqlite3_realloc64(void *p,uint64_t n) {return sql_resize(p,n);}

int SQLCALL sqlite3_status64(int op,int64_t *current,int64_t *peak,int reset) {
    if ((unsigned)op>=SqlStatusCount || !current || !peak) return 21;
    int kind=op==1 || op==2 || op==7?SqlMutexPageMemory:SqlMutexMemory;
    CRITICAL_SECTION *gate=&sql_static_mutex(kind)->gate;
    EnterCriticalSection(gate);
    int64_t now=sql_memory.current[op],high=sql_memory.peak[op];
    if (reset) sql_memory.peak[op]=now;
    LeaveCriticalSection(gate);
    *current=now;
    *peak=high;
    return 0;
}

int SQLCALL sqlite3_status(int op,int *current,int *peak,int reset) {
    if (!current || !peak) return 21;
    int64_t now,high;
    int rc=sqlite3_status64(op,&now,&high,reset);
    if (!rc) {*current=(int)now;*peak=(int)high;}
    return rc;
}

int64_t SQLCALL sqlite3_memory_used(void) {
    int64_t now,high;
    sqlite3_status64(SqlMemoryUsed,&now,&high,0);
    return now;
}
int64_t SQLCALL sqlite3_memory_highwater(int reset) {
    int64_t now,high;
    sqlite3_status64(SqlMemoryUsed,&now,&high,reset);
    return high;
}
int64_t SQLCALL sqlite3_hard_heap_limit64(int64_t limit) {
    EnterCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    int64_t old=sql_memory.hard_limit;
    if (limit>=0) {
        sql_memory.hard_limit=limit;
        if (!sql_memory.soft_limit || sql_memory.soft_limit>limit) sql_memory.soft_limit=limit;
    }
    LeaveCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    return old;
}
int64_t SQLCALL sqlite3_soft_heap_limit64(int64_t limit) {
    EnterCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    int64_t old=sql_memory.soft_limit;
    if (limit>=0) {
        if (sql_memory.hard_limit && (!limit || limit>sql_memory.hard_limit)) limit=sql_memory.hard_limit;
        sql_memory.soft_limit=limit;
    }
    LeaveCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    return old;
}
void SQLCALL sqlite3_soft_heap_limit(int limit) {
    (void)sqlite3_soft_heap_limit64(limit>0?limit:0);
}
