#pragma once
#include <stddef.h>
#include <stdint.h>

/* 純路徑解析不查詢已安裝的計數器。宿主與客體共用語法、長度單位和輸出配置。 */
typedef struct {
    void *context;
    unsigned pointer_bytes, char_bytes;
    uintptr_t (*read)(void *, uintptr_t, unsigned);
    void (*write)(void *, uintptr_t, unsigned, uintptr_t);
    void (*copy)(void *, uintptr_t, uintptr_t, size_t);
    int (*lead_byte)(unsigned);
} PdhPathMemory;

typedef struct { unsigned begin, end; } PdhSlice;
typedef struct {
    PdhSlice machine, object, instance, parent, counter;
    uint32_t index;
} PdhParts;

#define PDH_PARSE_ARGUMENT 0xc0000bbdu
#define PDH_PARSE_MORE     0x800007d2u
#define PDH_PARSE_PATH     0xc0000bc4u
#define PDH_PARSE_INSTANCE 0xc0000bc5u

/* 收集語法符號的位置。DBCS 尾位元組即使等於反斜線也屬於前一個字元。 */
static inline unsigned pdh_tokenize(PdhPathMemory io, uintptr_t source, uint8_t *tokens, unsigned limit)
{
    unsigned pos = 0;
    while (pos < limit) {
        unsigned ch = (unsigned)io.read(io.context, source + pos * io.char_bytes, io.char_bytes);
        if (!ch) break;
        tokens[pos++] = ch < 128 ? (uint8_t)ch : 128;
        if (io.char_bytes == 1 && ch >= 128 && io.lead_byte(ch) && pos < limit &&
            io.read(io.context, source + pos, 1)) tokens[pos++] = 128;
    }
    return pos;
}

static inline int pdh_instance_parts(const uint8_t *text, unsigned first, unsigned end, PdhParts *parts)
{
    unsigned start = first;
    for (unsigned i = first; i < end; ++i) {
        switch (text[i]) {
        case '/':
            if (i == start || start != first) return 0;
            parts->parent.begin = start;
            parts->parent.end = i;
            start = i + 1;
            break;
        case '#':
            if (i == start || i + 1 == end) return 0;
            parts->instance.begin = start;
            parts->instance.end = i;
            for (++i; i < end; ++i) {
                unsigned digit = (unsigned)text[i] - '0';
                if (digit > 9 || parts->index > (UINT32_MAX - digit) / 10) return 0;
                parts->index = parts->index * 10 + digit;
            }
            return 1;
        case '\\': case '(': case ')':
            return 0;
        }
    }
    parts->instance.begin = start;
    parts->instance.end = end;
    return start < end;
}

static inline int pdh_counter_parts(const uint8_t *text, unsigned end, PdhParts *parts)
{
    if (end < 4 || text[0] != '\\') return 0;
    unsigned pos = 1;
    if (text[pos] == '\\') {
        for (++pos; pos < end && text[pos] != '\\'; ++pos) {}
        if (pos == 2 || pos == end) return 0;
        parts->machine.end = pos++;
    }
    parts->object.begin = pos;
    while (pos < end && text[pos] != '(' && text[pos] != '\\' && text[pos] != ')') ++pos;
    parts->object.end = pos;
    if (pos == parts->object.begin || pos == end) return 0;
    if (text[pos] == '(') {
        unsigned start = ++pos;
        while (pos < end && text[pos] != ')') ++pos;
        if (pos == end || !pdh_instance_parts(text, start, pos, parts)) return 0;
        ++pos;
    }
    if (pos == end || text[pos++] != '\\' || pos == end) return 0;
    parts->counter.begin = pos;
    parts->counter.end = end;
    /* 計數器名稱常有 /sec 或括號，這些都是最後一個欄位的內容。 */
    for (; pos < end; ++pos) if (text[pos] == '\\') return 0;
    return 1;
}

static inline void pdh_copy_field(PdhPathMemory io, uintptr_t output, uintptr_t source, PdhSlice part)
{
    size_t bytes = (part.end - part.begin) * io.char_bytes;
    if (bytes) io.copy(io.context, output, source + part.begin * io.char_bytes, bytes);
    io.write(io.context, output + bytes, io.char_bytes, 0);
}

static inline uint32_t pdh_parse_counter_path(PdhPathMemory io, uintptr_t input, uintptr_t output,
                                              uintptr_t size_at, uint32_t flags)
{
    if (!input || !size_at || flags) return PDH_PARSE_ARGUMENT;
    uint8_t tokens[2049];
    PdhParts parts = {{0,0},{0,0},{0,0},{0,0},{0,0},0};
    unsigned length = pdh_tokenize(io, input, tokens, sizeof(tokens));
    if (length == sizeof(tokens) || !pdh_counter_parts(tokens, length, &parts)) return PDH_PARSE_PATH;
    PdhSlice fields[] = {parts.machine, parts.object, parts.instance, parts.parent, parts.counter};
    unsigned required = io.pointer_bytes * 6;
    for (unsigned i = 0; i < 5; ++i)
        if (fields[i].end) required += (fields[i].end - fields[i].begin + 1) * io.char_bytes;
    unsigned capacity = (unsigned)io.read(io.context, size_at, 4);
    if (!output && capacity) return PDH_PARSE_ARGUMENT;
    io.write(io.context, size_at, 4, required);
    if (!output || capacity < required) return PDH_PARSE_MORE;
    uintptr_t tail = output + io.pointer_bytes * 6;
    for (unsigned i = 0; i < 5; ++i) {
        uintptr_t slot = output + (i == 4 ? 5 : i) * io.pointer_bytes;
        io.write(io.context, slot, io.pointer_bytes, fields[i].end ? tail : 0);
        if (fields[i].end) {
            pdh_copy_field(io, tail, input, fields[i]);
            tail += (fields[i].end - fields[i].begin + 1) * io.char_bytes;
        }
    }
    io.write(io.context, output + io.pointer_bytes * 4, 4, parts.index);
    return 0;
}

static inline uint32_t pdh_parse_instance_name(PdhPathMemory io, uintptr_t input,
        uintptr_t instance, uintptr_t instance_size, uintptr_t parent, uintptr_t parent_size, uintptr_t index)
{
    if (!input || !instance_size || !parent_size) return PDH_PARSE_ARGUMENT;
    uint8_t tokens[260];
    PdhParts parts = {{0,0},{0,0},{0,0},{0,0},{0,0},0};
    unsigned length = pdh_tokenize(io, input, tokens, sizeof(tokens));
    if (length == sizeof(tokens) || !pdh_instance_parts(tokens, 0, length, &parts)) return PDH_PARSE_INSTANCE;
    unsigned have_instance = (unsigned)io.read(io.context, instance_size, 4);
    unsigned have_parent = (unsigned)io.read(io.context, parent_size, 4);
    if ((!instance && have_instance) || (!parent && have_parent)) return PDH_PARSE_ARGUMENT;
    unsigned need_instance = parts.instance.end - parts.instance.begin + 1;
    unsigned need_parent = parts.parent.end - parts.parent.begin + 1;
    io.write(io.context, instance_size, 4, need_instance);
    io.write(io.context, parent_size, 4, need_parent);
    if (have_instance < need_instance || have_parent < need_parent) return PDH_PARSE_MORE;
    pdh_copy_field(io, instance, input, parts.instance);
    pdh_copy_field(io, parent, input, parts.parent);
    if (index) io.write(io.context, index, 4, parts.index);
    return 0;
}
