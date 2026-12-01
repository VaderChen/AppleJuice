#pragma once
#include <stdint.h>

/* 接續資料依序為 nParam 個 double、nCoord 個 double、mxLevel+1 個 uint32_t。 */
typedef struct {
    int64_t rowid;
    double parent_score;
    int32_t nparam,ncoord,level,max_level,parent_within,has_sql_values;
} SqlRtreeInput;
typedef struct {
    uint64_t user,destroy;
    double score;
    int32_t within,matched;
} SqlRtreeOutput;
