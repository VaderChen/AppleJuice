#pragma once
#include <stdint.h>

/* 兩種 Windows ABI 共用固定寬度。字串位址只在客體端解參照或由 GuestMemory 讀取。 */
typedef struct {
    uint32_t flags, type;
    int32_t width, precision;
    uint64_t value;
    uint32_t text_bytes;
    uint32_t limit;
} SqlFormatField;

enum { SqlLeft=1, SqlPlus=2, SqlSpace=4, SqlZero=8, SqlAlternate=16,
       SqlUtf8=32, SqlComma=64, SqlPrecision=128 };
enum { SqlLibraryVersion, SqlLibraryVersionNumber, SqlLibrarySource, SqlLibraryOption,
       SqlLibraryUsesOption, SqlLibraryError };
