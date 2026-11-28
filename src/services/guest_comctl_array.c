/* 常駐客體直接呼叫 IStream 與 Windows 回呼，陣列配置、排序及索引異動沿用共用服務。 */
#include <stdint.h>
#include <limits.h>

#define EXPORT __declspec(dllexport)
#define IMPORT __declspec(dllimport)
#define CALL __stdcall

typedef struct {
    int count;
    void **items;
    void *heap;
    int growth, capacity;
} Dpa;

typedef struct {
    int count;
    unsigned char *items;
    int capacity, width, growth;
} Dsa;

typedef int (CALL *Compare)(void *, void *, intptr_t);
typedef void *(CALL *Merge)(unsigned, void *, void *, intptr_t);
IMPORT Dpa *CALL DPA_Create(int);
IMPORT int CALL DPA_Destroy(Dpa *);
IMPORT int CALL DPA_InsertPtr(Dpa *, int, void *);
IMPORT void *CALL DPA_DeletePtr(Dpa *, int);
IMPORT int CALL DPA_Sort(Dpa *, Compare, intptr_t);
IMPORT Dsa *CALL DSA_Create(int, int);
IMPORT int CALL DSA_Destroy(Dsa *);
IMPORT int CALL DSA_SetItem(Dsa *, int, const void *);

EXPORT uint64_t CALL DPA_GetSize(const Dpa *a) {
    return a ? sizeof(*a) + (uint64_t)a->capacity * sizeof(*a->items) : 0;
}

EXPORT uint64_t CALL DSA_GetSize(const Dsa *a) {
    return a ? sizeof(*a) + (uint64_t)a->capacity * (unsigned)a->width : 0;
}

EXPORT Dsa *CALL DSA_Clone(const Dsa *source) {
    if (!source) return 0;
    Dsa *copy = DSA_Create(source->width, source->growth);
    if (!copy || !source->count) return copy;
    /* 先擴充到最後一項，只配置一次，成功後才複製資料。 */
    uintptr_t prefix = (uintptr_t)(source->count - 1) * (unsigned)source->width;
    if (!DSA_SetItem(copy, source->count - 1, source->items + prefix)) {
        DSA_Destroy(copy);
        return 0;
    }
    for (uintptr_t i = 0; i < prefix; ++i) copy->items[i] = source->items[i];
    return copy;
}

EXPORT int CALL DPA_Merge(Dpa *dst, Dpa *src, unsigned flags, Compare compare, Merge merge, intptr_t context) {
    enum { SORTED = 1, UNION = 4, INTERSECT = 8, MATCH = 1, REMOVE = 2, INSERT = 3 };
    if (!dst || !src || !compare || !merge) return 0;
    if (!(flags & SORTED) && (!DPA_Sort(dst, compare, context) || !DPA_Sort(src, compare, context))) return 0;
    int left = dst->count, right = src->count;
    while (left || right) {
        int order = !right ? 1 : !left ? -1 : compare(dst->items[left-1], src->items[right-1], context);
        if (order == 0) {
            void *item = merge(MATCH, dst->items[--left], src->items[--right], context);
            if (!item) return 0;
            dst->items[left] = item;
        } else if (order < 0) {
            void *item = src->items[--right];
            if (flags & UNION) {
                void *added = merge(INSERT, item, 0, context);
                if (!added || DPA_InsertPtr(dst, left, added) < 0) return 0;
            }
        } else {
            --left;
            if (flags & INTERSECT) merge(REMOVE, DPA_DeletePtr(dst, left), 0, context);
        }
    }
    return 1;
}

typedef struct Stream Stream;
typedef int32_t Result;
typedef struct {
    void (CALL *unknown[3])(void);
    Result (CALL *read)(Stream *, void *, uint32_t, uint32_t *);
    Result (CALL *write)(Stream *, const void *, uint32_t, uint32_t *);
    Result (CALL *seek)(Stream *, int64_t, uint32_t, uint64_t *);
} StreamMethods;
struct Stream { const StreamMethods *methods; };
typedef struct { int index; void *item; } ItemInfo;
typedef Result (CALL *Transfer)(ItemInfo *, Stream *, void *);
typedef struct { uint32_t size, version, count; } StreamHeader;
enum { INVALID = (int32_t)0x80070057u, FAIL = (int32_t)0x80004005u, NO_MEMORY = (int32_t)0x8007000eu };

EXPORT Result CALL DPA_LoadStream(Dpa **out, Transfer decode, Stream *stream, void *context) {
    if (!out || !decode || !stream) return INVALID;
    *out = 0;
    uint64_t start;
    Result hr = stream->methods->seek(stream, 0, 1, &start);
    if (hr) return hr;
    StreamHeader header;
    uint32_t received = 0;
    hr = stream->methods->read(stream, &header, sizeof(header), &received);
    if (hr) return hr;
    if (received != sizeof(header) || header.size < sizeof(header) || header.version != 1) {
        stream->methods->seek(stream, (int64_t)start, 0, 0);
        return FAIL;
    }
    if (header.count > UINT_MAX / (2 * sizeof(void *))) return NO_MEMORY;
    Dpa *a = DPA_Create((int)header.count);
    if (!a) return NO_MEMORY;
    for (uint32_t i = 0; i < header.count; ++i) {
        ItemInfo item = {(int)i, 0};
        if (decode(&item, stream, context)) { hr = 1; break; }
        if (DPA_InsertPtr(a, (int)i, item.item) < 0) {
            DPA_Destroy(a);
            return NO_MEMORY;
        }
    }
    *out = a;
    return hr;
}

EXPORT Result CALL DPA_SaveStream(Dpa *a, Transfer encode, Stream *stream, void *context) {
    if (!a || !encode || !stream) return INVALID;
    uint64_t start, end;
    Result hr = stream->methods->seek(stream, 0, 1, &start);
    if (hr) return hr;
    StreamHeader header = {sizeof(StreamHeader), 1, 0};
    hr = stream->methods->write(stream, &header, sizeof(header), 0);
    if (hr) {
        stream->methods->seek(stream, (int64_t)start, 0, 0);
        return hr;
    }
    if (!a->count) return 0;
    Result completion = 0;
    while (header.count < (unsigned)a->count) {
        ItemInfo item = {(int)header.count, a->items[header.count]};
        if (encode(&item, stream, context)) { completion = 1; break; }
        ++header.count;
    }
    hr = stream->methods->seek(stream, 0, 1, &end);
    if (hr) return hr;
    hr = stream->methods->seek(stream, (int64_t)start, 0, 0);
    if (hr) return hr;
    header.size = (uint32_t)(end-start);
    hr = stream->methods->write(stream, &header, sizeof(header), 0);
    Result restore = stream->methods->seek(stream, (int64_t)end, 0, 0);
    return hr ? hr : restore ? restore : completion;
}

/* 固定本機記憶體的擁有者、搬移、清零及錯誤狀態沿用 Kernel32。 */
IMPORT void *CALL LocalAlloc(unsigned, uintptr_t);
IMPORT void *CALL LocalReAlloc(void *, uintptr_t, unsigned);
IMPORT void *CALL LocalFree(void *);
IMPORT uintptr_t CALL LocalSize(void *);

enum { LOCAL_MOVABLE = 2, LOCAL_ZERO = 0x40 };
EXPORT void *CALL ControlAlloc(uint32_t size) {
    return LocalAlloc(LOCAL_ZERO, size);
}
EXPORT void *CALL ControlReAlloc(void *block, uint32_t size) {
    return block ? LocalReAlloc(block, size, LOCAL_MOVABLE | LOCAL_ZERO) : ControlAlloc(size);
}
EXPORT int CALL ControlFree(void *block) {
    return LocalFree(block) == 0;
}
EXPORT uint32_t CALL ControlGetSize(void *block) {
    return (uint32_t)LocalSize(block);
}

/* ANSI 的長度包含終止字元，寬字元回傳值以不含終止字元的 UTF-16 單元計。 */
static uintptr_t string_units(const void *s, unsigned width) {
    uintptr_t length = 0;
    if (width == 1) {
        const unsigned char *a = s;
        while (a[length]) ++length;
    } else {
        const uint16_t *w = s;
        while (w[length]) ++length;
    }
    return length;
}

static void copy_bytes(void *target, const void *source, uintptr_t size) {
    unsigned char *out = target;
    const unsigned char *in = source;
    if (out == in) return;
    if ((uintptr_t)out - (uintptr_t)in < size) {
        while (size) { --size; out[size] = in[size]; }
    } else {
        for (uintptr_t i = 0; i < size; ++i) out[i] = in[i];
    }
}

static int get_string(const void *source, void *target, int capacity, unsigned width) {
    const int ansi = width == 1;
    if (source && (!target || (ansi && !capacity)))
        return (int)(string_units(source, width) + ansi);
    if (!target || capacity <= 0) return 0;
    uintptr_t units = source ? string_units(source, width) : 0;
    if (units >= (unsigned)capacity) units = (unsigned)capacity - 1;
    if (units) copy_bytes(target, source, units*width);
    if (ansi) ((unsigned char *)target)[units] = 0;
    else ((uint16_t *)target)[units] = 0;
    return (int)units + (ansi && source);
}

static int set_string(void **target, const void *source, unsigned width) {
    if (!target) return 0;
    void *old = *target;
    if (!source) {
        if (!ControlFree(old)) return 0;
        *target = 0;
        return 1;
    }
    if (old == source) return 1;
    uintptr_t length = string_units(source, width);
    if (length >= UINT32_MAX/width) return 0;
    uint32_t bytes = (uint32_t)(length + 1)*width;
    /* 子字串的來源可能隨舊區塊移動。複製完成再釋放，保留配置失敗時的原值。 */
    int shared = old && (uintptr_t)source >= (uintptr_t)old &&
                 (uintptr_t)source-(uintptr_t)old < LocalSize(old);
    void *fresh = shared ? ControlAlloc(bytes) : ControlReAlloc(old, bytes);
    if (!fresh) return 0;
    copy_bytes(fresh, source, bytes);
    if (shared) ControlFree(old);
    *target = fresh;
    return 1;
}

EXPORT int CALL ControlGetStringA(const char *s, char *out, int capacity) { return get_string(s,out,capacity,1); }
EXPORT int CALL ControlGetStringW(const uint16_t *s, uint16_t *out, int capacity) { return get_string(s,out,capacity,2); }
EXPORT int CALL ControlSetStringA(void **out, const char *s) { return set_string(out,s,1); }
EXPORT int CALL ControlSetStringW(void **out, const uint16_t *s) { return set_string(out,s,2); }

#include "guest_comctl_menu_help.inc"
