/* 編入原生 SQLite。客體 Windows heap 的實際儲存空間與資料庫頁面共用
   記帳鎖、額度和頁面回收機制；任何一端取得的統計都包含另一端的使用量。 */
#include "sqlite_heap_call.h"
#include <limits.h>

static void sqlite_guest_status_change(int op, int64_t change){
    while(change < -INT_MAX){
        sqlite3StatusDown(op, INT_MAX);
        change += INT_MAX;
    }
    sqlite3StatusUp(op, (int)change);
}

static int sqlite_guest_charge(int64_t bytes, int64_t count, int request){
    static int64_t guest_bytes, guest_blocks;
    if(request < 0 || bytes > INT_MAX || count > 1) return SQLITE_MISUSE;
    sqlite3_mutex_enter(mem0.mutex);
    int rc = SQLITE_OK;
    if(request) sqlite3StatusHighwater(SQLITE_STATUS_MALLOC_SIZE, request);
    if(bytes > 0 && mem0.alarmThreshold > 0){
        sqlite3_int64 used = sqlite3StatusValue(SQLITE_STATUS_MEMORY_USED);
        int pressure = used >= mem0.alarmThreshold - bytes;
        AtomicStore(&mem0.nearlyFull, pressure);
        if(pressure) sqlite3MallocAlarm((int)bytes);
    }
    if(bytes < -guest_bytes || count < -guest_blocks ||
       (bytes > 0 && guest_bytes > INT64_MAX - bytes)){
        rc = SQLITE_MISUSE;
    }else if(bytes > 0 && mem0.hardLimit > 0 &&
             sqlite3StatusValue(SQLITE_STATUS_MEMORY_USED) >= mem0.hardLimit - bytes){
        rc = SQLITE_NOMEM;
    }else{
        guest_bytes += bytes;
        guest_blocks += count;
        sqlite_guest_status_change(SQLITE_STATUS_MEMORY_USED, bytes);
        sqlite_guest_status_change(SQLITE_STATUS_MALLOC_COUNT, count);
    }
    sqlite3_mutex_leave(mem0.mutex);
    return rc;
}

int applejuice_sqlite_heap(SqlHeapRequest *q){
    int rc = sqlite3_initialize();
    if(rc != SQLITE_OK) return rc;
    switch(q->op){
    case SqlHeapAdjust: return sqlite_guest_charge(q->bytes, q->count, q->parameter);
    case SqlHeapStatus: {
        sqlite3_int64 now, high;
        rc = sqlite3_status64(q->parameter, &now, &high, q->count != 0);
        if(rc == SQLITE_OK){q->bytes = now; q->count = high;}
        return rc;
    }
    case SqlHeapSoftLimit: q->bytes = sqlite3_soft_heap_limit64(q->bytes); break;
    case SqlHeapHardLimit: q->bytes = sqlite3_hard_heap_limit64(q->bytes); break;
    case SqlHeapRelease: q->bytes = sqlite3_release_memory(q->parameter); break;
    default: return SQLITE_MISUSE;
    }
    return SQLITE_OK;
}
