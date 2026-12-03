/* 各 PDB 獨立配置寫入緩衝與字串表。TAGID 是檔案位置，擴充緩衝不會改變它。 */
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <string.h>
#include "sdb_write_layout.h"

__declspec(dllimport) void WINAPI SdbCloseDatabase(SdbWriteState *);
typedef struct { uint32_t hash, offset; } StringSlot;
#define ADDRESS(type, value) ((type *)(uintptr_t)(value))

static int lock_writer(SdbWriteState *db) {
    if (!db || db->magic != SDB_WRITE_MAGIC) return 0;
    AcquireSRWLockExclusive((PSRWLOCK)&db->lock);
    if (db->magic == SDB_WRITE_MAGIC) return 1;
    ReleaseSRWLockExclusive((PSRWLOCK)&db->lock);
    return 0;
}

static void unlock_writer(SdbWriteState *db) { ReleaseSRWLockExclusive((PSRWLOCK)&db->lock); }

static int room(const SdbWriteState *db, uint64_t tag_bytes, uint64_t text_bytes, unsigned nodes) {
    const int table = db->strings.used || text_bytes;
    return SDB_FILE_HEADER + (uint64_t)db->tags.used + tag_bytes + db->strings.used + text_bytes +
               (table ? SDB_LIST_HEADER : 0) <= SDB_LIMIT &&
           (uint64_t)db->tag_count + db->string_count + table + nodes <= SDB_INDEX_LIMIT;
}

static uint8_t *reserve(SdbWriteState *db, SdbWriteBuffer *buf, uint32_t extra) {
    const uint32_t needed = buf->used + extra; /* 呼叫端已以 64 位元確認總長。 */
    if (needed > buf->capacity) {
        uint32_t capacity = buf->capacity ? buf->capacity : 256;
        while (capacity < needed) capacity *= 2;
        HANDLE heap = (HANDLE)(uintptr_t)db->heap;
        void *block = buf->address ? HeapReAlloc(heap, 0, ADDRESS(void, buf->address), capacity)
                                   : HeapAlloc(heap, 0, capacity);
        if (!block) return NULL;
        buf->address = (uintptr_t)block;
        buf->capacity = capacity;
    }
    return ADDRESS(uint8_t, buf->address) + buf->used;
}

static void put16(uint8_t *out, uint16_t n) {
    out[0] = (uint8_t)n;
    out[1] = (uint8_t)(n >> 8);
}
static void put32(uint8_t *out, uint32_t n) {
    put16(out, (uint16_t)n);
    put16(out + 2, (uint16_t)(n >> 16));
}

static BOOL scalar_tag(SdbWriteState *db, uint16_t tag, unsigned type, uint64_t value, unsigned size) {
    if ((tag >> 12) != type || !lock_writer(db)) return FALSE;
    const unsigned length = size + 2 + sdb_padding(type, size);
    uint8_t *out = room(db, length, 0, 1) ? reserve(db, &db->tags, length) : NULL;
    if (out) {
        put16(out, tag);
        for (unsigned i = 0; i < size; ++i) out[2 + i] = (uint8_t)(value >> (i * 8));
        if (length > size + 2) out[length - 1] = 0;
        db->tags.used += length;
        ++db->tag_count;
    }
    unlock_writer(db);
    return out != NULL;
}

BOOL WINAPI SdbWriteNULLTag(SdbWriteState *db, WORD tag) { return scalar_tag(db, tag, 1, 0, 0); }
BOOL WINAPI SdbWriteBYTETag(SdbWriteState *db, WORD tag, BYTE n) { return scalar_tag(db, tag, 2, n, 1); }
BOOL WINAPI SdbWriteWORDTag(SdbWriteState *db, WORD tag, WORD n) { return scalar_tag(db, tag, 3, n, 2); }
BOOL WINAPI SdbWriteDWORDTag(SdbWriteState *db, WORD tag, DWORD n) { return scalar_tag(db, tag, 4, n, 4); }
BOOL WINAPI SdbWriteQWORDTag(SdbWriteState *db, WORD tag, ULONGLONG n) { return scalar_tag(db, tag, 5, n, 8); }
BOOL WINAPI SdbWriteStringRefTag(SdbWriteState *db, WORD tag, DWORD id) { return scalar_tag(db, tag, 6, id, 4); }

DWORD WINAPI SdbBeginWriteListTag(SdbWriteState *db, WORD tag) {
    if (tag >> 12 != 7 || !lock_writer(db)) return 0;
    DWORD id = 0;
    if (db->depth < 64 && room(db, 6, 0, 1)) {
        uint8_t *out = reserve(db, &db->tags, 6);
        if (out) {
            id = SDB_FILE_HEADER + db->tags.used;
            put16(out, tag);
            put32(out + 2, db->open_list); /* 完成前暫存上層串列，完成時換成實際長度。 */
            db->tags.used += 6;
            db->open_list = id;
            ++db->depth;
            ++db->tag_count;
        }
    }
    unlock_writer(db);
    return id;
}

BOOL WINAPI SdbEndWriteListTag(SdbWriteState *db, DWORD id) {
    if (!lock_writer(db)) return FALSE;
    const BOOL valid = id && db->open_list == id;
    if (valid) {
        uint32_t offset = id - SDB_FILE_HEADER;
        uint8_t *out = ADDRESS(uint8_t, db->tags.address) + offset;
        db->open_list = sdb_u32(out + 2);
        put32(out + 2, db->tags.used - offset - 6);
        --db->depth;
    }
    unlock_writer(db);
    return valid;
}

static BOOL append_bytes(SdbWriteState *db, WORD tag, const void *data, uint32_t size) {
    const uint32_t pad = sdb_padding(tag >> 12, size);
    if (!room(db, (uint64_t)size + 6 + pad, 0, 1)) return FALSE;
    uint8_t *out = reserve(db, &db->tags, size + 6 + pad);
    if (!out) return FALSE;
    put16(out, tag);
    put32(out + 2, size);
    if (size) memcpy(out + 6, data, size);
    if (pad) out[size + 6] = 0;
    db->tags.used += size + 6 + pad;
    ++db->tag_count;
    return TRUE;
}

BOOL WINAPI SdbWriteBinaryTag(SdbWriteState *db, WORD tag, const void *data, DWORD size) {
    if (tag >> 12 != 9 || (!data && size) || !lock_writer(db)) return FALSE;
    BOOL result = append_bytes(db, tag, data, size);
    unlock_writer(db);
    return result;
}

BOOL WINAPI SdbWriteBinaryTagFromFile(SdbWriteState *db, WORD tag, LPCWSTR path) {
    if (tag >> 12 != 9 || !path || !lock_writer(db)) return FALSE;
    BOOL result = FALSE;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER length;
        if (GetFileSizeEx(file, &length) && length.QuadPart >= 0 && length.QuadPart <= SDB_LIMIT &&
            room(db, (uint64_t)length.QuadPart + 6 + sdb_padding(9, length.LowPart), 0, 1)) {
            DWORD size = length.LowPart, done = 0;
            const unsigned pad = sdb_padding(9, size);
            uint8_t *out = reserve(db, &db->tags, size + 6 + pad);
            if (out) {
                while (done < size) {
                    DWORD got;
                    if (!ReadFile(file, out + 6 + done, size - done, &got, NULL) || !got) break;
                    done += got;
                }
                if (done == size) {
                    put16(out, tag);
                    put32(out + 2, size);
                    if (pad) out[size + 6] = 0;
                    db->tags.used += size + 6 + pad;
                    ++db->tag_count;
                    result = TRUE;
                }
            }
        }
        CloseHandle(file);
    }
    unlock_writer(db);
    return result;
}

static StringSlot *lookup_string(const SdbWriteState *db, uint32_t hash, const WCHAR *text, uint32_t size) {
    StringSlot *slots = ADDRESS(StringSlot, db->string_index);
    const uint32_t mask = db->index_slots - 1;
    uint32_t i = hash & mask;
    while (slots[i].offset) {
        const uint8_t *entry = ADDRESS(uint8_t, db->strings.address) + slots[i].offset - SDB_LIST_HEADER;
        if (slots[i].hash == hash && sdb_u32(entry + 2) == size && !memcmp(entry + 6, text, size)) break;
        i = (i + 1) & mask;
    }
    return slots + i;
}

static BOOL grow_index(SdbWriteState *db) {
    const uint32_t count = db->index_slots ? db->index_slots * 2 : 16;
    HANDLE heap = (HANDLE)(uintptr_t)db->heap;
    StringSlot *slots = HeapAlloc(heap, HEAP_ZERO_MEMORY, count * sizeof(*slots));
    if (!slots) return FALSE;
    StringSlot *old = ADDRESS(StringSlot, db->string_index);
    for (uint32_t i = 0; i < db->index_slots; ++i) {
        if (!old[i].offset) continue;
        uint32_t j = old[i].hash & (count - 1);
        while (slots[j].offset) j = (j + 1) & (count - 1);
        slots[j] = old[i];
    }
    if (old) HeapFree(heap, 0, old);
    db->string_index = (uintptr_t)slots;
    db->index_slots = count;
    return TRUE;
}

static BOOL append_string_ref(SdbWriteState *db, WORD tag, LPCWSTR text, uint32_t size, uint32_t hash) {
    if (!db->index_slots && !grow_index(db)) return FALSE;
    StringSlot *slot = lookup_string(db, hash, text, size);
    const BOOL fresh = !slot->offset;
    if (!room(db, 6, fresh ? (uint64_t)size + 6 : 0, fresh ? 2 : 1)) return FALSE;
    if (fresh && (db->string_count + 1) * 4 > db->index_slots * 3) {
        if (!grow_index(db)) return FALSE;
        slot = lookup_string(db, hash, text, size);
    }
    uint8_t *out = reserve(db, &db->tags, 6);
    if (!out) return FALSE;
    if (fresh) {
        uint8_t *item = reserve(db, &db->strings, size + 6);
        if (!item) return FALSE;
        put16(item, 0x8801);
        put32(item + 2, size);
        memcpy(item + 6, text, size);
        slot->hash = hash;
        slot->offset = SDB_LIST_HEADER + db->strings.used;
        db->strings.used += size + 6;
        ++db->string_count;
    }
    put16(out, tag);
    put32(out + 2, slot->offset);
    db->tags.used += 6;
    ++db->tag_count;
    return TRUE;
}

BOOL WINAPI SdbWriteStringTag(SdbWriteState *db, WORD tag, LPCWSTR text) {
    unsigned type = tag >> 12;
    if ((type != 6 && type != 8) || !text || !lock_writer(db)) return FALSE;
    uint32_t n = 0, hash = UINT32_C(2166136261);
    while (n < SDB_LIMIT / 2 && text[n]) {
        hash = (hash ^ text[n]) * UINT32_C(16777619);
        ++n;
    }
    BOOL ok = FALSE;
    if (n < SDB_LIMIT / 2) {
        const uint32_t bytes = (n + 1) * 2;
        ok = type == 6 ? append_string_ref(db, tag, text, bytes, hash) : append_bytes(db, tag, text, bytes);
    }
    unlock_writer(db);
    return ok;
}

static BOOL write_all(HANDLE file, const uint8_t *data, DWORD left) {
    while (left) {
        DWORD written;
        if (!WriteFile(file, data, left, &written, NULL)) return FALSE;
        if (!written) { SetLastError(ERROR_WRITE_FAULT); return FALSE; }
        data += written;
        left -= written;
    }
    return TRUE;
}

void WINAPI SdbCloseDatabaseWrite(SdbWriteState *db) {
    if (!lock_writer(db)) return;
    db->magic = SDB_WRITE_CLOSING;
    const uint32_t header[] = {db->major, db->minor, UINT32_C(0x66626473)};
    HANDLE file = (HANDLE)(uintptr_t)db->file;
    DWORD error = 0;
    if (db->depth) error = ERROR_INVALID_DATA;
    else if (!write_all(file, (const uint8_t *)header, sizeof(header)) ||
             !write_all(file, ADDRESS(uint8_t, db->tags.address), db->tags.used)) error = GetLastError();
    else if (db->strings.used) {
        uint8_t list[6];
        put16(list, 0x7801);
        put32(list + 2, db->strings.used);
        if (!write_all(file, list, sizeof(list)) ||
            !write_all(file, ADDRESS(uint8_t, db->strings.address), db->strings.used)) error = GetLastError();
    }
    if (error) {
        LARGE_INTEGER zero;
        zero.QuadPart = 0;
        if (SetFilePointerEx(file, zero, NULL, FILE_BEGIN)) SetEndOfFile(file);
    }
    unlock_writer(db);
    SdbCloseDatabase(db);
    if (error) SetLastError(error);
}

#include "sdb_guid_index.inc"
