#pragma once
#include <stdint.h>

/* 借用值以陳述式與欄號定位。複製值的 key 是客體配置的位址，宿主只用作索引。 */
typedef struct {
    uint64_t db, stmt, key;
    int32_t column;
    uint32_t reserved;
} SqlValueRef;
enum { SqlValueArgument=1 };
enum {
    SqlValueProbe, SqlValueDuplicate, SqlValueFree, SqlValueType, SqlValueNumericType,
    SqlValueInt, SqlValueInt64, SqlValueDouble, SqlValueBytes, SqlValueBytes16,
    SqlValueEncoding, SqlValueSubtype, SqlValueNochange, SqlValueFrombind, SqlValuePointer,
    SqlValueBlob, SqlValueText, SqlValueText16, SqlValueText16Le, SqlValueText16Be
};
