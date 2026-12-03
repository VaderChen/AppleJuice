/* PDB 由宿主配置，緩衝區存於各寫入器的 Windows 私有堆積。位址欄兩種 ABI 同寬。 */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "sdb_reader.h"

enum { SDB_WRITE_MAGIC = 0x31574453, SDB_WRITE_CLOSING = 0x32574453, SDB_FILE_HEADER = 12, SDB_LIST_HEADER = 6 };
typedef struct {
    uint64_t address;
    uint32_t used, capacity;
} SdbWriteBuffer;

typedef struct {
    uint32_t magic, open_list;
    uint64_t file, heap, lock;
    SdbWriteBuffer tags, strings;
    uint64_t string_index;
    uint32_t index_slots, string_count, tag_count, depth;
    uint32_t major, minor;
} SdbWriteState;

#ifdef __cplusplus
static_assert(sizeof(SdbWriteState) == 96 && offsetof(SdbWriteState, tags) == 32);
#else
_Static_assert(sizeof(SdbWriteState) == 96 && offsetof(SdbWriteState, tags) == 32, "SDB write ABI");
#endif
