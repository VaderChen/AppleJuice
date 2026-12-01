/* SQLite 的配置器使用模組私有的 Windows heap。每個區塊開頭記錄可供呼叫端
   使用的容量；配置器的標頭不計入 sqlite3_msize 或 MEMORY_USED。 */
#include "sqlite_heap_call.h"
DECLSPEC_IMPORT int WINAPI HeapCall(SqlHeapRequest *);
enum { SqlMemoryUsed=0, SqlStatusCount=10 };
static struct {
    HANDLE heap;
    int64_t bytes,blocks;
} sql_memory;

static int sql_heap_call(int kind,SqlHeapRequest *q) {
    CRITICAL_SECTION *gate=&sql_static_mutex(kind)->gate;
    EnterCriticalSection(gate);
    int rc=HeapCall(q);
    LeaveCriticalSection(gate);
    return rc;
}

static int sql_adjust_memory(int64_t bytes,int64_t blocks,int request) {
    SqlHeapRequest q={SqlHeapAdjust,request,bytes,blocks};
    int rc=HeapCall(&q);
    if(!rc){sql_memory.bytes+=bytes;sql_memory.blocks+=blocks;}
    return rc;
}

uint64_t SQLCALL sqlite3_msize(void *p) {
    return p?((const uint64_t *)p)[-1]:0;
}

void SQLCALL sqlite3_free(void *p) {
    if (!p) return;
    EnterCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    uint64_t *header=(uint64_t *)p-1;
    int64_t bytes=(int64_t)*header;
    if (HeapFree(sql_memory.heap,0,header)) sql_adjust_memory(-bytes,-1,0);
    LeaveCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
}

static void *sql_resize(void *p,uint64_t requested) {
    if (!requested) {sqlite3_free(p);return NULL;}
    if (requested>UINT64_C(0x7ffffeff)) return NULL;
    int64_t size=(int64_t)((requested+7)&~UINT64_C(7));
    int64_t old=(int64_t)sqlite3_msize(p);
    if (p && old==size) return p;

    EnterCriticalSection(&sql_static_mutex(SqlMutexMemory)->gate);
    int64_t growth=size-old;
    uint64_t *block=NULL;
    if (!sql_memory.heap) sql_memory.heap=HeapCreate(0,0,0);
    if (sql_memory.heap && (growth<0 || !sql_adjust_memory(growth,!p,(int)requested))) {
        size_t total=(size_t)size+sizeof(*block);
        block=p?HeapReAlloc(sql_memory.heap,0,(uint64_t *)p-1,total):
                HeapAlloc(sql_memory.heap,0,total);
        if (block) {
            *block=(uint64_t)size;
            if(growth<0)sql_adjust_memory(growth,0,(int)requested);
        }else if(growth>0)sql_adjust_memory(-growth,p?0:-1,0);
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
    SqlHeapRequest q={SqlHeapStatus,op,0,reset};
    int kind=op==1 || op==2 || op==7?SqlMutexPageMemory:SqlMutexMemory;
    int rc=sql_heap_call(kind,&q);
    if(!rc){*current=q.bytes;*peak=q.count;}
    return rc;
}

int SQLCALL sqlite3_status(int op,int *current,int *peak,int reset) {
    if (!current || !peak) return 21;
    int64_t now,high;
    int rc=sqlite3_status64(op,&now,&high,reset);
    if (!rc) {*current=(int)now;*peak=(int)high;}
    return rc;
}

int64_t SQLCALL sqlite3_memory_used(void) {
    SqlHeapRequest q={SqlHeapStatus,SqlMemoryUsed,0,0};
    return sql_heap_call(SqlMutexMemory,&q)?0:q.bytes;
}
int64_t SQLCALL sqlite3_memory_highwater(int reset) {
    SqlHeapRequest q={SqlHeapStatus,SqlMemoryUsed,0,reset};
    return sql_heap_call(SqlMutexMemory,&q)?0:q.count;
}
int64_t SQLCALL sqlite3_hard_heap_limit64(int64_t limit) {
    SqlHeapRequest q={SqlHeapHardLimit,0,limit,0};
    return sql_heap_call(SqlMutexMemory,&q)?-1:q.bytes;
}
int64_t SQLCALL sqlite3_soft_heap_limit64(int64_t limit) {
    SqlHeapRequest q={SqlHeapSoftLimit,0,limit,0};
    return sql_heap_call(SqlMutexMemory,&q)?-1:q.bytes;
}
void SQLCALL sqlite3_soft_heap_limit(int limit) {
    (void)sqlite3_soft_heap_limit64(limit>0?limit:0);
}
int SQLCALL sqlite3_release_memory(int bytes) {
    SqlHeapRequest q={SqlHeapRelease,bytes,0,0};
    return sql_heap_call(SqlMutexPageMemory,&q)?0:(int)q.bytes;
}
