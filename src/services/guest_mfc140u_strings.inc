#include "mfc140u_string_abi.h"
#include <limits.h>

#undef iswspace
__declspec(dllimport) int __cdecl iswspace(WCHAR);
__declspec(dllimport) int __cdecl _ismbblead(unsigned int);
__declspec(dllimport) int __cdecl _ismbcspace(unsigned int);

enum { string_ansi = 1, string_wide = 2 };

static MfcStringData *string_data(const MfcString *string) {
    return (MfcStringData *)string->characters - 1;
}

static unsigned string_unit(const void *buffer, int index, unsigned width) {
    return width == string_wide ? ((const WCHAR *)buffer)[index] : ((const unsigned char *)buffer)[index];
}

static void string_store(void *buffer, int index, unsigned width, unsigned value) {
    if (width == string_wide)
        ((WCHAR *)buffer)[index] = (WCHAR)value;
    else
        ((unsigned char *)buffer)[index] = (unsigned char)value;
}

static int string_length(const void *buffer, unsigned width) {
    if (!buffer)
        return 0;
    int length = 0;
    while (string_unit(buffer, length, width)) {
        if (length == INT_MAX)
            AfxThrowMemoryException();
        ++length;
    }
    return length;
}

static const void *string_offset(const void *buffer, int index, unsigned width) {
    return (const unsigned char *)buffer + (size_t)index * width;
}

static void string_move(void *destination, const void *source, size_t count) {
    unsigned char *out = destination;
    const unsigned char *in = source;
    if ((uintptr_t)out > (uintptr_t)in && (uintptr_t)out - (uintptr_t)in < count) {
        while (count) {
            --count;
            out[count] = in[count];
        }
    } else {
        for (size_t index = 0; index < count; ++index)
            out[index] = in[index];
    }
}

static void string_attach(MfcString *string, MfcStringData *data) { string->characters = data + 1; }

static LONG string_refs(const MfcStringData *data) { return __atomic_load_n(&data->refs, __ATOMIC_ACQUIRE); }

static void string_release(MfcStringData *data) {
    if (__atomic_sub_fetch(&data->refs, 1, __ATOMIC_ACQ_REL) <= 0)
        data->manager->vtable->free(data->manager, data);
}

static void string_ref(MfcStringData *data) { __atomic_add_fetch(&data->refs, 1, __ATOMIC_RELAXED); }

static size_t string_block_size(int capacity, unsigned width) {
    if (capacity < 0 || (width != string_ansi && width != string_wide) ||
        (size_t)capacity >= (SIZE_MAX - sizeof(MfcStringData)) / width)
        return 0;
    return sizeof(MfcStringData) + ((size_t)capacity + 1) * width;
}

static MfcStringData *__attribute__((thiscall)) default_string_allocate(MfcStringManager *manager, int capacity, int width) {
    const size_t size = string_block_size(capacity, width);
    MfcStringData *data = size ? HeapAlloc(state_heap, 0, size) : NULL;
    if (data) {
        *data = (MfcStringData){manager, 0, capacity, 1};
        string_store(data + 1, 0, width, 0);
    }
    return data;
}

static void __attribute__((thiscall)) default_string_free(MfcStringManager *manager, MfcStringData *data) {
    (void)manager;
    HeapFree(state_heap, 0, data);
}

static MfcStringData *__attribute__((thiscall)) default_string_reallocate(MfcStringManager *manager,
                                                                        MfcStringData *data, int capacity, int width) {
    (void)manager;
    const size_t size = string_block_size(capacity, width);
    if (!size || capacity < data->length)
        return NULL;
    data = HeapReAlloc(state_heap, 0, data, size);
    if (data)
        data->capacity = capacity;
    return data;
}

static MfcStringData *__attribute__((thiscall)) default_string_nil(MfcStringManager *manager);
static MfcStringManager *__attribute__((thiscall)) default_string_clone(MfcStringManager *manager) { return manager; }
static const MfcStringManagerVtable default_string_vtable = {
    default_string_allocate, default_string_free, default_string_reallocate, default_string_nil, default_string_clone
};
static MfcStringManager default_string_manager = {&default_string_vtable};
static struct { MfcStringData data; WCHAR zero[2]; } default_nil = {{&default_string_manager, 0, 0, 2}, {0, 0}};

static MfcStringData *__attribute__((thiscall)) default_string_nil(MfcStringManager *manager) {
    (void)manager;
    string_ref(&default_nil.data);
    return &default_nil.data;
}

MfcStringManager *WINAPI AfxGetStringManager(void) { return &default_string_manager; }

static MfcStringData *string_new(MfcStringManager *manager, int capacity, unsigned width) {
    if (!string_block_size(capacity, width))
        AfxThrowMemoryException();
    MfcStringData *data = manager->vtable->allocate(manager, capacity, width);
    if (!data)
        AfxThrowMemoryException();
    return data;
}

static MfcStringManager *string_clone_manager(MfcStringManager *manager) {
    MfcStringManager *clone = manager->vtable->clone(manager);
    if (!clone)
        AfxThrowMemoryException();
    return clone;
}

static MfcStringData *string_copy_data(MfcStringData *data, int capacity, unsigned width, MfcStringManager *manager) {
    MfcStringData *copy = string_new(manager, capacity, width);
    string_move(copy + 1, data + 1, ((size_t)data->length + 1) * width);
    copy->length = data->length;
    return copy;
}

static MfcStringData *string_clone_data(MfcStringData *data, unsigned width) {
    MfcStringManager *manager = string_clone_manager(data->manager);
    if (manager != data->manager || string_refs(data) < 0)
        return string_copy_data(data, data->length, width, manager);
    string_ref(data);
    return data;
}

static int string_growth(int capacity, int requested) {
    const int extra = capacity > 0x40000000 ? 0x100000 : capacity / 2;
    const int grown = capacity < INT_MAX - extra ? capacity + extra : INT_MAX;
    return grown > requested ? grown : requested;
}

static void *string_prepare(MfcString *string, int capacity, unsigned width) {
    if (capacity < 0)
        AfxThrowOleException(E_INVALIDARG);
    MfcStringData *data = string_data(string);
    if (capacity < data->length)
        capacity = data->length;
    if (string_refs(data) > 1) {
        MfcStringData *copy = string_copy_data(data, capacity, width, string_clone_manager(data->manager));
        string_attach(string, copy);
        string_release(data);
    } else if (capacity > data->capacity) {
        const int grown = string_growth(data->capacity, capacity);
        MfcStringManager *manager = data->manager;
        MfcStringData *replaced = string_block_size(grown, width)
            ? manager->vtable->reallocate(manager, data, grown, width) : NULL;
        if (!replaced)
            AfxThrowMemoryException();
        string_attach(string, replaced);
    }
    return string->characters;
}

static void string_set_length(MfcString *string, int length, unsigned width) {
    MfcStringData *data = string_data(string);
    if (length < 0 || length > data->capacity)
        AfxThrowOleException(E_INVALIDARG);
    data->length = length;
    string_store(string->characters, length, width, 0);
}

MfcString *__attribute__((thiscall)) MfcStringInitManager(MfcString *string, MfcStringManager *manager) {
    if (!manager)
        AfxThrowOleException(E_INVALIDARG);
    string_attach(string, manager->vtable->nil(manager));
    return string;
}

MfcString *__attribute__((thiscall)) MfcStringInit(MfcString *string) {
    return MfcStringInitManager(string, AfxGetStringManager());
}

void __attribute__((thiscall)) MfcStringDestroy(MfcString *string) { string_release(string_data(string)); }

static void string_empty(MfcString *string, unsigned width) {
    MfcStringData *data = string_data(string);
    if (data->length == 0)
        return;
    if (string_refs(data) < 0) {
        string_set_length(string, 0, width);
    } else {
        MfcStringManager *manager = data->manager;
        string_attach(string, manager->vtable->nil(manager));
        string_release(data);
    }
}

static void string_replace_content(MfcString *string, int start, const void *source, int count, unsigned width) {
    if (count < 0 || (count && !source))
        AfxThrowOleException(E_INVALIDARG);
    if (count > INT_MAX - start)
        AfxThrowMemoryException();
    const uintptr_t offset = (uintptr_t)source - (uintptr_t)string->characters;
    const size_t current_size = ((size_t)string_data(string)->length + 1) * width;
    unsigned char *buffer = string_prepare(string, start + count, width);
    if (offset < current_size)
        source = buffer + offset;
    string_move(buffer + (size_t)start * width, source, (size_t)count * width);
    string_set_length(string, start + count, width);
}

// CSimpleStringT::Append(PCXSTR, int)：長度止於第一個 NUL（StringLengthN）；負長度或總長溢位丟 E_INVALIDARG。
static void string_append_text(MfcString *string, const void *source, int count, unsigned width) {
    if (count < 0)
        AfxThrowOleException(E_INVALIDARG);
    int length = 0;
    if (source)
        while (length < count && string_unit(source, length, width))
            ++length;
    const int current = string_data(string)->length;
    if (length > INT_MAX - current)
        AfxThrowOleException(E_INVALIDARG);
    if (length)
        string_replace_content(string, current, source, length, width);
}

static void string_set(MfcString *string, const void *source, int count, unsigned width) {
    if (count == 0)
        string_empty(string, width);
    else
        string_replace_content(string, 0, source, count, width);
}

static MfcString *string_assign(MfcString *string, const MfcString *source, unsigned width) {
    MfcStringData *from = string_data(source), *to = string_data(string);
    if (from == to)
        return string;
    if (from->manager == to->manager && string_refs(to) >= 0) {
        string_attach(string, string_clone_data(from, width));
        string_release(to);
    } else {
        string_set(string, source->characters, from->length, width);
    }
    return string;
}

static MfcString *string_init_chars(MfcString *string, const void *buffer, int length, MfcStringManager *manager, unsigned width) {
    if (length < 0 || (length && !buffer) || !manager)
        AfxThrowOleException(E_INVALIDARG);
    if (!length)
        return MfcStringInitManager(string, manager);
    MfcStringData *data = string_new(manager, length, width);
    string_attach(string, data);
    string_move(data + 1, buffer, (size_t)length * width);
    string_set_length(string, length, width);
    return string;
}

static MfcString *string_init_repeated(MfcString *string, unsigned character, int count, unsigned width) {
    MfcStringManager *manager = AfxGetStringManager();
    if (count <= 0)
        return MfcStringInitManager(string, manager);
    MfcStringData *data = string_new(manager, count, width);
    string_attach(string, data);
    for (int index = 0; index < count; ++index)
        string_store(data + 1, index, width, character);
    string_set_length(string, count, width);
    return string;
}

static MfcString *string_init_pointer(MfcString *string, const void *ptr, MfcStringManager *manager, unsigned width) {
    if (!ptr || !IS_INTRESOURCE(ptr))
        return string_init_chars(string, ptr, string_length(ptr, width), manager, width);
    MfcStringInitManager(string, manager);
    const UINT id = (UINT)(uintptr_t)ptr;
    HINSTANCE instance = AfxFindStringResourceHandle(id);
    if (!instance)
        return string;
    const WCHAR *resource = NULL;
    const int length = LoadStringW(instance, id, (WCHAR *)&resource, 0);
    if (length <= 0)
        return string;
    if (width == string_wide) {
        string_set(string, resource, length, width);
    } else {
        const int bytes = WideCharToMultiByte(CP_THREAD_ACP, 0, resource, length, NULL, 0, NULL, NULL);
        if (bytes > 0) {
            char *buffer = string_prepare(string, bytes, width);
            string_set_length(string, WideCharToMultiByte(CP_THREAD_ACP, 0, resource, length, buffer, bytes, NULL, NULL), width);
        }
    }
    return string;
}

static void string_release_buffer(MfcString *string, int count, unsigned width) {
    if (count == -1) {
        const int capacity = string_data(string)->capacity;
        count = 0;
        while (count < capacity && string_unit(string->characters, count, width))
            ++count;
    }
    string_set_length(string, count, width);
}

static void *string_lock(MfcString *string, unsigned width) {
    void *characters = string_prepare(string, 0, width);
    MfcStringData *data = string_data(string);
    const LONG refs = string_refs(data);
    if (refs == LONG_MIN)
        AfxThrowOleException(E_INVALIDARG);
    __atomic_store_n(&data->refs, refs < 0 ? refs - 1 : -1, __ATOMIC_RELEASE);
    return characters;
}

void __attribute__((thiscall)) MfcStringUnlock(MfcString *string) {
    MfcStringData *data = string_data(string);
    const LONG refs = string_refs(data);
    if (refs < 0)
        __atomic_store_n(&data->refs, refs == -1 ? 1 : refs + 1, __ATOMIC_RELEASE);
}

static void string_free_extra(MfcString *string, unsigned width) {
    MfcStringData *data = string_data(string);
    if (data->capacity == data->length || string_refs(data) < 0)
        return;
    MfcStringManager *manager = data->manager;
    MfcStringData *copy = manager->vtable->allocate(manager, data->length, width);
    if (!copy)
        return;
    string_move(copy + 1, data + 1, ((size_t)data->length + 1) * width);
    copy->length = data->length;
    string_attach(string, copy);
    string_release(data);
}

const void *__attribute__((thiscall)) MfcStringGetString(const MfcString *string) { return string->characters; }
MfcStringData *__attribute__((thiscall)) MfcStringGetData(const MfcString *string) { return string_data(string); }
int __attribute__((thiscall)) MfcStringGetLength(const MfcString *string) { return string_data(string)->length; }
int __attribute__((thiscall)) MfcStringGetAllocLength(const MfcString *string) { return string_data(string)->capacity; }
BOOL __attribute__((thiscall)) MfcStringIsEmpty(const MfcString *string) { return string_data(string)->length == 0; }

MfcStringManager *__attribute__((thiscall)) MfcStringGetManager(const MfcString *string) {
    return string_clone_manager(string_data(string)->manager);
}

void __attribute__((thiscall)) MfcStringSetManager(MfcString *string, MfcStringManager *manager) {
    const MfcStringData *data = string_data(string);
    if (!manager || data->length || string_refs(data) < 0)
        AfxThrowOleException(E_INVALIDARG);
    MfcStringInitManager(string, manager);
    string_release((MfcStringData *)data);
}

static unsigned string_at(const MfcString *string, int position, unsigned width) {
    if (position < 0 || position > string_data(string)->length)
        AfxThrowOleException(E_INVALIDARG);
    return string_unit(string->characters, position, width);
}

static void string_set_at(MfcString *string, int position, unsigned character, unsigned width) {
    if (position < 0 || position >= string_data(string)->length)
        AfxThrowOleException(E_INVALIDARG);
    void *characters = string_prepare(string, 0, width);
    string_store(characters, position, width, character);
}

static void string_append_char(MfcString *string, unsigned character, unsigned width) {
    const int length = string_data(string)->length;
    if (length == INT_MAX)
        AfxThrowMemoryException();
    void *characters = string_prepare(string, length + 1, width);
    string_store(characters, length, width, character);
    string_set_length(string, length + 1, width);
}

static void string_truncate(MfcString *string, int length, unsigned width) {
    if (length < 0 || length > string_data(string)->length)
        AfxThrowOleException(E_INVALIDARG);
    if (length != string_data(string)->length) {
        string_prepare(string, length, width);
        string_set_length(string, length, width);
    }
}

static void string_concatenate(MfcString *out, const void *first, int first_length,
                               const void *second, int second_length, unsigned width) {
    if (first_length < 0 || second_length < 0 || (!first && first_length) || (!second && second_length))
        AfxThrowOleException(E_INVALIDARG);
    if (first_length > INT_MAX - second_length)
        AfxThrowMemoryException();
    const int length = first_length + second_length;
    MfcStringData *old = string_data(out);
    MfcStringData *data = string_new(string_clone_manager(old->manager), length, width);
    void *buffer = data + 1;
    string_move(buffer, first, (size_t)first_length * width);
    string_move((unsigned char *)buffer + (size_t)first_length * width, second, (size_t)second_length * width);
    string_attach(out, data);
    string_set_length(out, length, width);
    string_release(old);
}

static BOOL string_equal_unit(const void *target, unsigned character, unsigned width) {
    for (int index = 0, step; (step = (int)string_unit(target, index, width));) {
        if (width == string_ansi && step >= 0x80 && _ismbblead(step) && string_unit(target, index + 1, width)) {
            index += 2;
        } else {
            if ((unsigned)step == character)
                return TRUE;
            ++index;
        }
    }
    return FALSE;
}

enum MfcTrimKind { trim_character, trim_set, trim_space };
typedef struct MfcTrimMatch { enum MfcTrimKind kind; unsigned character; const void *set; } MfcTrimMatch;

static BOOL string_trim_match(const MfcTrimMatch *match, unsigned character, unsigned width) {
    switch (match->kind) {
    case trim_character: return character == match->character;
    case trim_set: return string_equal_unit(match->set, character, width);
    case trim_space:
        if (character < 0x80)
            return character == ' ' || (character >= '\t' && character <= '\r');
        return width == string_wide ? iswspace((WCHAR)character) != 0 : _ismbcspace(character) != 0;
    }
    return FALSE;
}

static int string_step(const void *buffer, int at, unsigned width, unsigned unit) {
    return width == string_ansi && unit >= 0x80 && _ismbblead(unit) && string_unit(buffer, at + 1, width) ? 2 : 1;
}

static MfcString *string_trim(MfcString *string, MfcTrimMatch match, unsigned width, BOOL left, BOOL right) {
    if (match.kind == trim_set && (!match.set || !string_unit(match.set, 0, width)))
        return string;
    if (right) {
        const void *characters = string->characters;
        int trailing = -1;
        for (int index = 0; index < string_data(string)->length;) {
            const unsigned unit = string_unit(characters, index, width);
            if (!unit)
                break;
            if (!string_trim_match(&match, unit, width))
                trailing = -1;
            else if (trailing < 0)
                trailing = index;
            index += string_step(characters, index, width, unit);
        }
        if (trailing >= 0)
            string_truncate(string, trailing, width);
    }
    if (left) {
        const void *characters = string->characters;
        int index = 0;
        const int length = string_data(string)->length;
        while (index < length) {
            const unsigned unit = string_unit(characters, index, width);
            if (!unit || !string_trim_match(&match, unit, width))
                break;
            index += string_step(characters, index, width, unit);
        }
        if (index) {
            void *buffer = string_prepare(string, length, width);
            string_move(buffer, string_offset(buffer, index, width), ((size_t)(length - index) + 1) * width);
            string_set_length(string, length - index, width);
        }
    }
    return string;
}

static MfcString *string_slice(const MfcString *string, MfcString *out, int start, int count, unsigned width) {
    MfcStringData *data = string_data(string);
    if (start < 0)
        start = 0;
    if (start > data->length)
        start = data->length;
    const int available = data->length - start;
    if (count < 0)
        count = 0;
    if (count > available)
        count = available;
    if (start == 0 && count == data->length) {
        string_attach(out, string_clone_data(data, width));
        return out;
    }
    return string_init_chars(out, string_offset(string->characters, start, width), count,
                             string_clone_manager(data->manager), width);
}

static int string_delete(MfcString *string, int start, int count, unsigned width) {
    const int length = string_data(string)->length;
    if (start < 0)
        start = 0;
    if (count <= 0 || start >= length)
        return length;
    if (count > length - start)
        count = length - start;
    unsigned char *buffer = string_prepare(string, length, width);
    string_move(buffer + (size_t)start * width, buffer + (size_t)(start + count) * width,
                ((size_t)(length - start - count) + 1) * width);
    string_set_length(string, length - count, width);
    return length - count;
}

static unsigned string_mb_unit(const void *buffer, int at, unsigned width, int *step) {
    const unsigned unit = string_unit(buffer, at, width);
    *step = string_step(buffer, at, width, unit);
    return *step == 2 ? (unit << 8) | string_unit(buffer, at + 1, width) : unit;
}

static BOOL string_contains(const void *set, unsigned unit, unsigned width) {
    if (set) {
        int step;
        for (int at = 0; string_unit(set, at, width); at += step)
            if (string_mb_unit(set, at, width, &step) == unit)
                return TRUE;
    }
    return FALSE;
}

static int string_remove(MfcString *string, unsigned character, unsigned width) {
    const int length = string_data(string)->length;
    unsigned char *buffer = string_prepare(string, length, width);
    int write = 0, step, removed = 0;
    for (int at = 0; at < length; at += step) {
        const unsigned unit = string_unit(buffer, at, width);
        step = string_step(buffer, at, width, unit);
        if (unit == character) {
            removed += step;
        } else {
            string_move(buffer + (size_t)write * width, buffer + (size_t)at * width, (size_t)step * width);
            write += step;
        }
    }
    string_set_length(string, write, width);
    return removed;
}

static int string_find_unit(const MfcString *string, unsigned character, int start, unsigned width, BOOL reverse) {
    if (start < 0 || (!reverse && start >= string_data(string)->length))
        return -1;
    int result = -1, step = 1;
    for (int at = start; ; at += step) {
        const unsigned unit = string_mb_unit(string->characters, at, width, &step);
        if (unit == character) {
            if (!reverse)
                return at;
            result = at;
        }
        if (!unit)
            return result;
    }
}

static int string_find_text(const MfcString *string, const void *text, int start, unsigned width) {
    if (!text || start < 0 || start > string_data(string)->length)
        return -1;
    const int length = string_length(text, width);
    const void *source = string->characters;
    for (int at = start; ; ) {
        int match = 0;
        while (match < length && string_unit(source, at + match, width) == string_unit(text, match, width))
            ++match;
        if (match == length)
            return at;
        const unsigned unit = string_unit(source, at, width);
        if (!unit)
            return -1;
        at += string_step(source, at, width, unit);
    }
}

static int string_span(const MfcString *string, const void *set, unsigned width, BOOL include) {
    int at = 0, step;
    while (string_unit(string->characters, at, width)) {
        const unsigned unit = string_mb_unit(string->characters, at, width, &step);
        if (string_contains(set, unit, width) != include)
            break;
        at += step;
    }
    return at;
}

#define MFC_STRING_METHOD(result, name, args) result __attribute__((thiscall)) MfcString##name args
#define MFC_STRING_BUFFER(suffix, Char, width) \
    MFC_STRING_METHOD(MfcString *, InitCopy##suffix, (MfcString *out, const MfcString *in)) { \
        string_attach(out, string_clone_data(string_data(in), width)); return out; \
    } \
    MFC_STRING_METHOD(MfcString *, InitPointer##suffix, (MfcString *out, const Char *p)) { \
        return string_init_pointer(out, p, AfxGetStringManager(), width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitCount##suffix, (MfcString *out, const Char *p, int count)) { \
        return string_init_chars(out, p, count, AfxGetStringManager(), width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitManagerPointer##suffix, (MfcString *out, const Char *p, MfcStringManager *m)) { \
        return string_init_pointer(out, p, m, width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitManagerCount##suffix, (MfcString *out, const Char *p, int n, MfcStringManager *m)) { \
        return string_init_chars(out, p, n, m, width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitSimplePointer##suffix, (MfcString *out, const Char *p, MfcStringManager *m)) { \
        return string_init_chars(out, p, string_length(p, width), m, width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitRepeat##suffix, (MfcString *out, Char ch, int count)) { \
        return string_init_repeated(out, (unsigned)ch, count, width); \
    } \
    MFC_STRING_METHOD(MfcString *, Assign##suffix, (MfcString *out, const MfcString *in)) { \
        return string_assign(out, in, width); \
    } \
    MFC_STRING_METHOD(MfcString *, AssignPointer##suffix, (MfcString *out, const Char *p)) { \
        string_set(out, p, string_length(p, width), width); return out; \
    } \
    MFC_STRING_METHOD(MfcString *, AppendPointer##suffix, (MfcString *out, const Char *p)) { \
        string_append_text(out, p, string_length(p, width), width); \
        return out; \
    } \
    MFC_STRING_METHOD(MfcString *, AppendString##suffix, (MfcString *out, const MfcString *in)) { \
        string_append_text(out, in->characters, string_data(in)->length, width); \
        return out; \
    } \
    MFC_STRING_METHOD(MfcString *, AppendUnit##suffix, (MfcString *out, Char ch)) { \
        string_append_char(out, (unsigned)ch, width); return out; \
    } \
    MFC_STRING_METHOD(void, AppendCount##suffix, (MfcString *out, const Char *p, int count)) { \
        string_append_text(out, p, count, width); \
    } \
    MFC_STRING_METHOD(void, AppendChar##suffix, (MfcString *out, Char ch)) { string_append_char(out, (unsigned)ch, width); } \
    MFC_STRING_METHOD(void, Empty##suffix, (MfcString *out)) { string_empty(out, width); } \
    MFC_STRING_METHOD(void, FreeExtra##suffix, (MfcString *out)) { string_free_extra(out, width); } \
    MFC_STRING_METHOD(Char *, GetBufferN##suffix, (MfcString *out, int count)) { return string_prepare(out, count, width); } \
    MFC_STRING_METHOD(Char *, GetBuffer##suffix, (MfcString *out)) { return string_prepare(out, 0, width); } \
    MFC_STRING_METHOD(Char *, GetBufferSetLength##suffix, (MfcString *out, int count)) { \
        void *buffer = string_prepare(out, count, width); string_set_length(out, count, width); return buffer; \
    } \
    MFC_STRING_METHOD(void, ReleaseBuffer##suffix, (MfcString *out, int count)) { string_release_buffer(out, count, width); } \
    MFC_STRING_METHOD(void, SetLength##suffix, (MfcString *out, int count)) { string_set_length(out, count, width); } \
    MFC_STRING_METHOD(Char *, Lock##suffix, (MfcString *out)) { return string_lock(out, width); } \
    MFC_STRING_METHOD(Char, GetAt##suffix, (const MfcString *out, int at)) { return (Char)string_at(out, at, width); } \
    MFC_STRING_METHOD(void, SetAt##suffix, (MfcString *out, int at, Char ch)) { string_set_at(out, at, (unsigned)ch, width); } \
    MFC_STRING_METHOD(void, SetString##suffix, (MfcString *out, const Char *p)) { string_set(out, p, string_length(p, width), width); } \
    MFC_STRING_METHOD(void, SetStringN##suffix, (MfcString *out, const Char *p, int count)) { string_set(out, p, count, width); } \
    MFC_STRING_METHOD(void, Truncate##suffix, (MfcString *out, int count)) { string_truncate(out, count, width); } \
    void __cdecl MfcStringConcatenate##suffix(MfcString *out, const Char *a, int a_length, const Char *b, int b_length) { \
        string_concatenate(out, a, a_length, b, b_length, width); \
    } \
    int __cdecl MfcStringStringLength##suffix(const Char *text) { \
        return string_length(text, width); \
    }

MFC_STRING_BUFFER(W, WCHAR, string_wide)
MFC_STRING_BUFFER(A, char, string_ansi)
#undef MFC_STRING_BUFFER

// MSVC x86 以第一個堆疊參數傳入依值回傳的 CStringT 位置。
#define MFC_STRING_TEXT(suffix, Char, width) \
    MFC_STRING_METHOD(MfcString *, Left##suffix, (const MfcString *s, MfcString *out, int count)) { \
        return string_slice(s, out, 0, count, width); \
    } \
    MFC_STRING_METHOD(MfcString *, Right##suffix, (const MfcString *s, MfcString *out, int count)) { \
        const int length = string_data(s)->length; \
        return string_slice(s, out, count <= 0 ? length : count < length ? length - count : 0, count, width); \
    } \
    MFC_STRING_METHOD(MfcString *, Mid##suffix, (const MfcString *s, MfcString *out, int start)) { \
        return string_slice(s, out, start, INT_MAX, width); \
    } \
    MFC_STRING_METHOD(MfcString *, MidN##suffix, (const MfcString *s, MfcString *out, int start, int count)) { \
        return string_slice(s, out, start, count, width); \
    } \
    MFC_STRING_METHOD(int, Delete##suffix, (MfcString *s, int start, int count)) { return string_delete(s, start, count, width); } \
    MFC_STRING_METHOD(int, Remove##suffix, (MfcString *s, Char character)) { return string_remove(s, (unsigned)character, width); } \
    MFC_STRING_METHOD(int, FindUnit##suffix, (const MfcString *s, Char ch, int start)) { \
        return string_find_unit(s, (unsigned)ch, start, width, FALSE); \
    } \
    MFC_STRING_METHOD(int, ReverseFind##suffix, (const MfcString *s, Char ch)) { \
        return string_find_unit(s, (unsigned)ch, 0, width, TRUE); \
    } \
    MFC_STRING_METHOD(int, FindText##suffix, (const MfcString *s, const Char *text, int start)) { \
        return string_find_text(s, text, start, width); \
    } \
    MFC_STRING_METHOD(int, FindOneOf##suffix, (const MfcString *s, const Char *set)) { \
        const int index = string_span(s, set, width, FALSE); \
        return string_unit(s->characters, index, width) ? index : -1; \
    } \
    MFC_STRING_METHOD(MfcString *, SpanIncluding##suffix, (const MfcString *s, MfcString *out, const Char *set)) { \
        return string_slice(s, out, 0, string_span(s, set, width, TRUE), width); \
    } \
    MFC_STRING_METHOD(MfcString *, SpanExcluding##suffix, (const MfcString *s, MfcString *out, const Char *set)) { \
        return string_slice(s, out, 0, string_span(s, set, width, FALSE), width); \
    }

MFC_STRING_TEXT(W, WCHAR, string_wide)
MFC_STRING_TEXT(A, unsigned char, string_ansi)
#undef MFC_STRING_TEXT

#define MFC_TRIM_METHODS(side, suffix, Char, width, left, right) \
    MFC_STRING_METHOD(MfcString *, Trim##side##Unit##suffix, (MfcString *string, Char ch)) { \
        const unsigned unit = width == string_wide ? (WCHAR)ch : (unsigned char)ch; \
        return string_trim(string, (MfcTrimMatch){trim_character, unit, NULL}, width, left, right); \
    } \
    MFC_STRING_METHOD(MfcString *, Trim##side##Set##suffix, (MfcString *string, const Char *set)) { \
        return string_trim(string, (MfcTrimMatch){trim_set, 0, set}, width, left, right); \
    } \
    MFC_STRING_METHOD(MfcString *, Trim##side##Space##suffix, (MfcString *string)) { \
        return string_trim(string, (MfcTrimMatch){trim_space, 0, NULL}, width, left, right); \
    }

MFC_TRIM_METHODS(Both, W, WCHAR, string_wide, TRUE, TRUE)
MFC_TRIM_METHODS(Left, W, WCHAR, string_wide, TRUE, FALSE)
MFC_TRIM_METHODS(Right, W, WCHAR, string_wide, FALSE, TRUE)
MFC_TRIM_METHODS(Both, A, char, string_ansi, TRUE, TRUE)
MFC_TRIM_METHODS(Left, A, char, string_ansi, TRUE, FALSE)
MFC_TRIM_METHODS(Right, A, char, string_ansi, FALSE, TRUE)
#undef MFC_TRIM_METHODS
#undef MFC_STRING_METHOD
