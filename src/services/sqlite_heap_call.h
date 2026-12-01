#pragma once
#include <stdint.h>

/* 兩種客體 ABI 共用此結構。bytes / count 在狀態查詢時傳回目前用量與峰值。 */
typedef struct {
    int32_t op, parameter;
    int64_t bytes, count;
} SqlHeapRequest;
enum { SqlHeapAdjust, SqlHeapStatus, SqlHeapSoftLimit, SqlHeapHardLimit, SqlHeapRelease };

#ifdef __cplusplus
extern "C" {
#endif
int applejuice_sqlite_heap(SqlHeapRequest *q);
#ifdef __cplusplus
}
#endif
