#pragma once
#include <stdint.h>

/* 所有欄位都是客體位址，唯有呼叫中的 token 由宿主分配。 */
typedef struct {
    uint64_t user,scalar,step,final,value,inverse,destroy,free_guest;
} SqlFunctionDef;
enum {
    SqlRegisterUtf8, SqlRegisterUtf16, SqlRegisterWindow, SqlOverload
};
enum {
    SqlResultNull,SqlResultInt,SqlResultInt64,SqlResultDouble,SqlResultZero,SqlResultZero64,
    SqlResultBlob,SqlResultText,SqlResultValue,SqlResultPointer,SqlResultSubtype,SqlResultError,
    SqlResultError16,SqlResultErrorCode,SqlResultNoMem,SqlResultTooBig,SqlAggregateCount,
    SqlAggregateMemory,SqlAggregatePublish,SqlGetAux,SqlSetAux
};
