// MFC 集合類別：CPlex、CObList／CPtrList／CStringList、陣列與雜湊對應。
// 版面與例外語義依 x86 MFC 14 ABI：ENSURE 失敗擲 CInvalidArgException，配置失敗擲 CMemoryException。
#include "mfc140u_collections_abi.h"

#define MFC_BEFORE_START ((POSITION)(INT_PTR)-1)
#define MFC_ENSURE(condition) do { if (!(condition)) AfxThrowInvalidArgException(); } while (0)

static void *mfc_allocate(size_t size);
static void mfc_release(void *block) { free(block); }

static void mfc_zero(void *target, size_t size) {
    unsigned char *at = target;
    while (size--)
        *at++ = 0;
}

static void mfc_move(void *target, const void *source, size_t size) {
    string_move(target, source, size);
}

// ---- CPlex ----

MfcPlex *WINAPI MfcPlexCreate(MfcPlex **head, UINT_PTR count, UINT_PTR element) {
    if (!count || !element || count > (SIZE_MAX - sizeof(MfcPlex)) / element)
        AfxThrowInvalidArgException();
    MfcPlex *block = mfc_allocate(sizeof(MfcPlex) + count * element);
    block->next = *head;
    *head = block;
    return block;
}

void __attribute__((thiscall)) MfcPlexFreeDataChain(MfcPlex *block) {
    while (block) {
        MfcPlex *next = block->next;
        mfc_release(block);
        block = next;
    }
}

static void *plex_data(MfcPlex *block) { return block + 1; }

// ---- 串列 ----

typedef enum { list_pointer, list_string } MfcListKind;

static MfcListNode *list_new_node(MfcList *list, MfcListNode *previous, MfcListNode *next, MfcListKind kind) {
    if (!list->free) {
        MfcPlex *block = MfcPlexCreate(&list->blocks, (UINT_PTR)list->block_size, sizeof(MfcListNode));
        MfcListNode *node = (MfcListNode *)plex_data(block) + list->block_size - 1;
        for (INT_PTR index = list->block_size - 1; index >= 0; --index, --node) {
            node->next = list->free;
            list->free = node;
        }
    }
    MfcListNode *node = list->free;
    list->free = node->next;
    node->previous = previous;
    node->next = next;
    ++list->count;
    if (kind == list_string)
        MfcStringInit((MfcString *)&node->data);
    else
        node->data = NULL;
    return node;
}

static void list_remove_all(MfcList *list, MfcListKind kind) {
    if (kind == list_string)
        for (MfcListNode *node = list->head; node; node = node->next)
            MfcStringDestroy((MfcString *)&node->data);
    list->count = 0;
    list->head = list->tail = list->free = NULL;
    MfcPlexFreeDataChain(list->blocks);
    list->blocks = NULL;
}

static void list_free_node(MfcList *list, MfcListNode *node, MfcListKind kind) {
    MFC_ENSURE(node);
    if (kind == list_string)
        MfcStringDestroy((MfcString *)&node->data);
    node->next = list->free;
    list->free = node;
    if (--list->count == 0)
        list_remove_all(list, kind);
}

static MfcListNode *list_add_head(MfcList *list, MfcListKind kind) {
    MfcListNode *node = list_new_node(list, NULL, list->head, kind);
    if (list->head)
        list->head->previous = node;
    else
        list->tail = node;
    list->head = node;
    return node;
}

static MfcListNode *list_add_tail(MfcList *list, MfcListKind kind) {
    MfcListNode *node = list_new_node(list, list->tail, NULL, kind);
    if (list->tail)
        list->tail->next = node;
    else
        list->head = node;
    list->tail = node;
    return node;
}

static MfcListNode *list_insert_before(MfcList *list, MfcListNode *at, MfcListKind kind) {
    if (!at)
        return list_add_head(list, kind);
    MfcListNode *node = list_new_node(list, at->previous, at, kind);
    if (at->previous)
        at->previous->next = node;
    else
        list->head = node;
    at->previous = node;
    return node;
}

static MfcListNode *list_insert_after(MfcList *list, MfcListNode *at, MfcListKind kind) {
    if (!at)
        return list_add_tail(list, kind);
    MfcListNode *node = list_new_node(list, at, at->next, kind);
    if (at->next)
        at->next->previous = node;
    else
        list->tail = node;
    at->next = node;
    return node;
}

static void list_unlink(MfcList *list, MfcListNode *node, MfcListKind kind) {
    MFC_ENSURE(node);
    if (node == list->head)
        list->head = node->next;
    else
        node->previous->next = node->next;
    if (node == list->tail)
        list->tail = node->previous;
    else
        node->next->previous = node->previous;
    list_free_node(list, node, kind);
}

// CObList(INT_PTR) 不檢查區塊大小（MFC 14 只在除錯版 ASSERT）。
static MfcList *list_construct(MfcList *list, const void *vtable, INT_PTR block_size) {
    *list = (MfcList){.vtable = vtable, .block_size = block_size};
    return list;
}

// CObList／CPtrList（同版面，ICF 共用入口）。
POSITION __attribute__((thiscall)) MfcObListAddHead(MfcList *list, void *value) {
    MfcListNode *node = list_add_head(list, list_pointer);
    node->data = value;
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcObListAddTail(MfcList *list, void *value) {
    MfcListNode *node = list_add_tail(list, list_pointer);
    node->data = value;
    return (POSITION)node;
}

void __attribute__((thiscall)) MfcObListAddHeadList(MfcList *list, const MfcList *other) {
    MFC_ENSURE(other);
    for (const MfcListNode *node = other->tail; node; node = node->previous)
        MfcObListAddHead(list, node->data);
}

void __attribute__((thiscall)) MfcObListAddTailList(MfcList *list, const MfcList *other) {
    MFC_ENSURE(other);
    for (const MfcListNode *node = other->head; node; node = node->next)
        MfcObListAddTail(list, node->data);
}

void *__attribute__((thiscall)) MfcObListRemoveHead(MfcList *list) {
    MFC_ENSURE(list && list->head);
    MfcListNode *node = list->head;
    void *value = node->data;
    list->head = node->next;
    if (list->head)
        list->head->previous = NULL;
    else
        list->tail = NULL;
    list_free_node(list, node, list_pointer);
    return value;
}

void *__attribute__((thiscall)) MfcObListRemoveTail(MfcList *list) {
    MFC_ENSURE(list && list->tail);
    MfcListNode *node = list->tail;
    void *value = node->data;
    list->tail = node->previous;
    if (list->tail)
        list->tail->next = NULL;
    else
        list->head = NULL;
    list_free_node(list, node, list_pointer);
    return value;
}

POSITION __attribute__((thiscall)) MfcObListInsertBefore(MfcList *list, POSITION at, void *value) {
    MfcListNode *node = list_insert_before(list, (MfcListNode *)at, list_pointer);
    node->data = value;
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcObListInsertAfter(MfcList *list, POSITION at, void *value) {
    MfcListNode *node = list_insert_after(list, (MfcListNode *)at, list_pointer);
    node->data = value;
    return (POSITION)node;
}

void __attribute__((thiscall)) MfcObListRemoveAt(MfcList *list, POSITION at) {
    list_unlink(list, (MfcListNode *)at, list_pointer);
}

void __attribute__((thiscall)) MfcObListRemoveAll(MfcList *list) { list_remove_all(list, list_pointer); }

POSITION __attribute__((thiscall)) MfcObListFindIndex(const MfcList *list, INT_PTR index) {
    if (index >= list->count || index < 0)
        return NULL;
    MfcListNode *node = list->head;
    while (index--)
        node = node->next;
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcObListFind(const MfcList *list, void *value, POSITION after) {
    MfcListNode *node = after ? ((MfcListNode *)after)->next : list->head;
    for (; node; node = node->next)
        if (node->data == value)
            return (POSITION)node;
    return NULL;
}

MfcListNode *__attribute__((thiscall)) MfcObListNewNode(MfcList *list, MfcListNode *previous, MfcListNode *next) {
    return list_new_node(list, previous, next, list_pointer);
}

void __attribute__((thiscall)) MfcObListFreeNode(MfcList *list, MfcListNode *node) {
    list_free_node(list, node, list_pointer);
}

// CStringList
static MfcString *list_string_data(MfcListNode *node) { return (MfcString *)&node->data; }

static void string_assign_pointer(MfcString *string, const WCHAR *text) {
    string_set(string, text, text ? string_length(text, string_wide) : 0, string_wide);
}

static int string_compare_pointer(const MfcString *string, const WCHAR *text) {
    if (!text)
        AfxThrowOleException(E_INVALIDARG);
    // CStringT::Compare 使用 wcscmp 的序數比較。
    const WCHAR *at = string->characters;
    while (*at && *at == *text)
        ++at, ++text;
    return *at == *text ? 0 : 1;
}

POSITION __attribute__((thiscall)) MfcStringListAddHeadPointer(MfcList *list, const WCHAR *value) {
    MfcListNode *node = list_add_head(list, list_string);
    string_assign_pointer(list_string_data(node), value);
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcStringListAddHead(MfcList *list, const MfcString *value) {
    MfcListNode *node = list_add_head(list, list_string);
    string_assign(list_string_data(node), value, string_wide);
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcStringListAddTailPointer(MfcList *list, const WCHAR *value) {
    MfcListNode *node = list_add_tail(list, list_string);
    string_assign_pointer(list_string_data(node), value);
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcStringListAddTail(MfcList *list, const MfcString *value) {
    MfcListNode *node = list_add_tail(list, list_string);
    string_assign(list_string_data(node), value, string_wide);
    return (POSITION)node;
}

void __attribute__((thiscall)) MfcStringListAddHeadList(MfcList *list, const MfcList *other) {
    MFC_ENSURE(other);
    for (MfcListNode *node = other->tail; node; node = node->previous)
        MfcStringListAddHead(list, list_string_data(node));
}

void __attribute__((thiscall)) MfcStringListAddTailList(MfcList *list, const MfcList *other) {
    MFC_ENSURE(other);
    for (MfcListNode *node = other->head; node; node = node->next)
        MfcStringListAddTail(list, list_string_data(node));
}

POSITION __attribute__((thiscall)) MfcStringListInsertBefore(MfcList *list, POSITION at, const MfcString *value) {
    MfcListNode *node = list_insert_before(list, (MfcListNode *)at, list_string);
    string_assign(list_string_data(node), value, string_wide);
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcStringListInsertBeforePointer(MfcList *list, POSITION at, const WCHAR *value) {
    MfcListNode *node = list_insert_before(list, (MfcListNode *)at, list_string);
    string_assign_pointer(list_string_data(node), value);
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcStringListInsertAfter(MfcList *list, POSITION at, const MfcString *value) {
    MfcListNode *node = list_insert_after(list, (MfcListNode *)at, list_string);
    string_assign(list_string_data(node), value, string_wide);
    return (POSITION)node;
}

POSITION __attribute__((thiscall)) MfcStringListInsertAfterPointer(MfcList *list, POSITION at, const WCHAR *value) {
    MfcListNode *node = list_insert_after(list, (MfcListNode *)at, list_string);
    string_assign_pointer(list_string_data(node), value);
    return (POSITION)node;
}

MfcString *__attribute__((thiscall)) MfcStringListRemoveHead(MfcList *list, MfcString *out) {
    MFC_ENSURE(list && list->head);
    MfcListNode *node = list->head;
    MfcStringInit(out);
    string_assign(out, list_string_data(node), string_wide);
    list->head = node->next;
    if (list->head)
        list->head->previous = NULL;
    else
        list->tail = NULL;
    list_free_node(list, node, list_string);
    return out;
}

MfcString *__attribute__((thiscall)) MfcStringListRemoveTail(MfcList *list, MfcString *out) {
    MFC_ENSURE(list && list->tail);
    MfcListNode *node = list->tail;
    MfcStringInit(out);
    string_assign(out, list_string_data(node), string_wide);
    list->tail = node->previous;
    if (list->tail)
        list->tail->next = NULL;
    else
        list->head = NULL;
    list_free_node(list, node, list_string);
    return out;
}

void __attribute__((thiscall)) MfcStringListRemoveAt(MfcList *list, POSITION at) {
    list_unlink(list, (MfcListNode *)at, list_string);
}

void __attribute__((thiscall)) MfcStringListRemoveAll(MfcList *list) { list_remove_all(list, list_string); }

POSITION __attribute__((thiscall)) MfcStringListFind(const MfcList *list, const WCHAR *value, POSITION after) {
    MfcListNode *node = after ? ((MfcListNode *)after)->next : list->head;
    for (; node; node = node->next)
        if (string_compare_pointer(list_string_data(node), value) == 0)
            return (POSITION)node;
    return NULL;
}

MfcListNode *__attribute__((thiscall)) MfcStringListNewNode(MfcList *list, MfcListNode *previous, MfcListNode *next) {
    return list_new_node(list, previous, next, list_string);
}

void __attribute__((thiscall)) MfcStringListFreeNode(MfcList *list, MfcListNode *node) {
    list_free_node(list, node, list_string);
}

// ---- 陣列（元素大小 1、2、4 位元組；CStringArray 另行建構元素） ----

typedef enum { array_plain, array_string } MfcArrayKind;

static void array_construct_strings(MfcString *strings, INT_PTR count) {
    while (count-- > 0)
        MfcStringInit(strings++);
}

static void array_destroy_strings(MfcString *strings, INT_PTR count) {
    while (count-- > 0)
        MfcStringDestroy(strings++);
}

static void *array_element(const MfcArray *array, INT_PTR index, size_t element) {
    return (unsigned char *)array->data + (size_t)index * element;
}

static void array_set_size(MfcArray *array, INT_PTR size, INT_PTR grow_by, size_t element, MfcArrayKind kind) {
    if (size < 0)
        AfxThrowInvalidArgException();
    if (grow_by >= 0)
        array->grow_by = grow_by;
    if (size == 0) {
        if (kind == array_string)
            array_destroy_strings(array->data, array->size);
        mfc_release(array->data);
        array->data = NULL;
        array->size = array->max_size = 0;
    } else if (!array->data) {
        if ((size_t)size > SIZE_MAX / element)
            AfxThrowInvalidArgException();
        array->data = mfc_allocate((size_t)size * element);
        mfc_zero(array->data, (size_t)size * element);
        if (kind == array_string)
            array_construct_strings(array->data, size);
        array->size = array->max_size = size;
    } else if (size <= array->max_size) {
        if (size > array->size) {
            mfc_zero(array_element(array, array->size, element), (size_t)(size - array->size) * element);
            if (kind == array_string)
                array_construct_strings(array_element(array, array->size, element), size - array->size);
        } else if (kind == array_string && array->size > size) {
            array_destroy_strings(array_element(array, size, element), array->size - size);
        }
        array->size = size;
    } else {
        INT_PTR grow = array->grow_by;
        if (grow == 0) {
            grow = array->size / 8;
            grow = grow < 4 ? 4 : grow > 1024 ? 1024 : grow;
        }
        const INT_PTR max = size < array->max_size + grow ? array->max_size + grow : size;
        if (max < array->max_size || (size_t)max > SIZE_MAX / element)
            AfxThrowInvalidArgException();
        void *data = mfc_allocate((size_t)max * element);
        mfc_move(data, array->data, (size_t)array->size * element);
        unsigned char *added = (unsigned char *)data + (size_t)array->size * element;
        mfc_zero(added, (size_t)(size - array->size) * element);
        if (kind == array_string)
            array_construct_strings((MfcString *)added, size - array->size);
        mfc_release(array->data);
        array->data = data;
        array->size = size;
        array->max_size = max;
    }
}

static void array_store(MfcArray *array, INT_PTR index, const void *value, size_t element) {
    unsigned char *target = array_element(array, index, element);
    const unsigned char *source = value;
    for (size_t at = 0; at < element; ++at)
        target[at] = source[at];
}

static void array_free_extra(MfcArray *array, size_t element) {
    if (array->size == array->max_size)
        return;
    void *data = NULL;
    if (array->size) {
        data = mfc_allocate((size_t)array->size * element);
        mfc_move(data, array->data, (size_t)array->size * element);
    }
    mfc_release(array->data);
    array->data = data;
    array->max_size = array->size;
}

static void array_insert_empty(MfcArray *array, INT_PTR index, INT_PTR count, size_t element, MfcArrayKind kind) {
    if (index < 0 || count <= 0)
        AfxThrowInvalidArgException();
    if (index >= array->size) {
        array_set_size(array, index + count, -1, element, kind);
        return;
    }
    const INT_PTR old_size = array->size;
    array_set_size(array, array->size + count, -1, element, kind);
    if (kind == array_string)
        array_destroy_strings(array_element(array, old_size, element), count);
    mfc_move(array_element(array, index + count, element), array_element(array, index, element),
             (size_t)(old_size - index) * element);
    mfc_zero(array_element(array, index, element), (size_t)count * element);
    if (kind == array_string)
        array_construct_strings(array_element(array, index, element), count);
}

static void array_remove(MfcArray *array, INT_PTR index, INT_PTR count, size_t element, MfcArrayKind kind) {
    const INT_PTR upper = index + count;
    if (index < 0 || count < 0 || upper > array->size || upper < index || upper < count)
        AfxThrowInvalidArgException();
    if (kind == array_string)
        array_destroy_strings(array_element(array, index, element), count);
    const INT_PTR move = array->size - upper;
    if (move)
        mfc_move(array_element(array, index, element), array_element(array, upper, element), (size_t)move * element);
    array->size -= count;
}

#define MFC_PLAIN_ARRAY(Name, Type, element)                                                              \
    MfcArray *__attribute__((thiscall)) Mfc##Name##Construct(MfcArray *array);                            \
    void __attribute__((thiscall)) Mfc##Name##SetSize(MfcArray *array, INT_PTR size, INT_PTR grow_by) {  \
        array_set_size(array, size, grow_by, element, array_plain);                                       \
    }                                                                                                     \
    void __attribute__((thiscall)) Mfc##Name##FreeExtra(MfcArray *array) { array_free_extra(array, element); } \
    void __attribute__((thiscall)) Mfc##Name##SetAtGrow(MfcArray *array, INT_PTR index, Type value) {    \
        if (index < 0)                                                                                    \
            AfxThrowInvalidArgException();                                                                \
        if (index >= array->size)                                                                         \
            array_set_size(array, index + 1, -1, element, array_plain);                                   \
        array_store(array, index, &value, element);                                                      \
    }                                                                                                     \
    void __attribute__((thiscall)) Mfc##Name##InsertAt(MfcArray *array, INT_PTR index, Type value, INT_PTR count) { \
        array_insert_empty(array, index, count, element, array_plain);                                   \
        while (count--)                                                                                   \
            array_store(array, index++, &value, element);                                                \
    }                                                                                                     \
    void __attribute__((thiscall)) Mfc##Name##InsertArray(MfcArray *array, INT_PTR index, const MfcArray *other) { \
        if (!other || index < 0)                                                                          \
            AfxThrowInvalidArgException();                                                                \
        if (other->size > 0) {                                                                            \
            Mfc##Name##InsertAt(array, index, *(const Type *)other->data, other->size);                  \
            for (INT_PTR at = 0; at < other->size; ++at)                                                  \
                array_store(array, index + at, array_element(other, at, element), element);              \
        }                                                                                                 \
    }                                                                                                     \
    void __attribute__((thiscall)) Mfc##Name##RemoveAt(MfcArray *array, INT_PTR index, INT_PTR count) {  \
        array_remove(array, index, count, element, array_plain);                                          \
    }                                                                                                     \
    INT_PTR __attribute__((thiscall)) Mfc##Name##Append(MfcArray *array, const MfcArray *other) {        \
        if (array == other)                                                                               \
            AfxThrowInvalidArgException();                                                                \
        const INT_PTR old_size = array->size;                                                             \
        array_set_size(array, array->size + other->size, -1, element, array_plain);                      \
        mfc_move(array_element(array, old_size, element), other->data, (size_t)other->size * element);  \
        return old_size;                                                                                  \
    }                                                                                                     \
    void __attribute__((thiscall)) Mfc##Name##Copy(MfcArray *array, const MfcArray *other) {             \
        if (array == other)                                                                               \
            return;                                                                                       \
        array_set_size(array, other->size, -1, element, array_plain);                                    \
        mfc_move(array->data, other->data, (size_t)other->size * element);                               \
    }

MFC_PLAIN_ARRAY(DWordArray, DWORD, 4)
MFC_PLAIN_ARRAY(WordArray, WORD, 2)
MFC_PLAIN_ARRAY(ByteArray, BYTE, 1)
#undef MFC_PLAIN_ARRAY

// CStringArray
static MfcString *string_array_at(MfcArray *array, INT_PTR index) {
    return array_element(array, index, sizeof(MfcString));
}

void __attribute__((thiscall)) MfcStringArraySetSize(MfcArray *array, INT_PTR size, INT_PTR grow_by) {
    array_set_size(array, size, grow_by, sizeof(MfcString), array_string);
}

void __attribute__((thiscall)) MfcStringArrayFreeExtra(MfcArray *array) {
    array_free_extra(array, sizeof(MfcString));
}

void __attribute__((thiscall)) MfcStringArraySetAtGrow(MfcArray *array, INT_PTR index, const MfcString *value) {
    if (index < 0)
        AfxThrowInvalidArgException();
    if (index >= array->size)
        MfcStringArraySetSize(array, index + 1, -1);
    string_assign(string_array_at(array, index), value, string_wide);
}

void __attribute__((thiscall)) MfcStringArraySetAtGrowPointer(MfcArray *array, INT_PTR index, const WCHAR *value) {
    if (index < 0)
        AfxThrowInvalidArgException();
    if (index >= array->size)
        MfcStringArraySetSize(array, index + 1, -1);
    string_assign_pointer(string_array_at(array, index), value);
}

void __attribute__((thiscall)) MfcStringArrayInsertEmpty(MfcArray *array, INT_PTR index, INT_PTR count) {
    array_insert_empty(array, index, count, sizeof(MfcString), array_string);
}

void __attribute__((thiscall)) MfcStringArrayInsertAt(MfcArray *array, INT_PTR index, const MfcString *value, INT_PTR count) {
    MfcStringArrayInsertEmpty(array, index, count);
    while (count--)
        string_assign(string_array_at(array, index++), value, string_wide);
}

void __attribute__((thiscall)) MfcStringArrayInsertAtPointer(MfcArray *array, INT_PTR index, const WCHAR *value, INT_PTR count) {
    MfcStringArrayInsertEmpty(array, index, count);
    while (count--)
        string_assign_pointer(string_array_at(array, index++), value);
}

void __attribute__((thiscall)) MfcStringArrayInsertArray(MfcArray *array, INT_PTR index, const MfcArray *other) {
    if (!other || index < 0)
        AfxThrowInvalidArgException();
    if (other->size > 0) {
        MfcStringArrayInsertAt(array, index, string_array_at((MfcArray *)other, 0), other->size);
        for (INT_PTR at = 0; at < other->size; ++at)
            string_assign(string_array_at(array, index + at), string_array_at((MfcArray *)other, at), string_wide);
    }
}

void __attribute__((thiscall)) MfcStringArrayRemoveAt(MfcArray *array, INT_PTR index, INT_PTR count) {
    array_remove(array, index, count, sizeof(MfcString), array_string);
}

INT_PTR __attribute__((thiscall)) MfcStringArrayAppend(MfcArray *array, const MfcArray *other) {
    if (array == other)
        AfxThrowInvalidArgException();
    const INT_PTR old_size = array->size;
    MfcStringArraySetSize(array, array->size + other->size, -1);
    for (INT_PTR at = 0; at < other->size; ++at)
        string_assign(string_array_at(array, old_size + at), string_array_at((MfcArray *)other, at), string_wide);
    return old_size;
}

void __attribute__((thiscall)) MfcStringArrayCopy(MfcArray *array, const MfcArray *other) {
    if (array == other)
        return;
    MfcStringArraySetSize(array, other->size, -1);
    for (INT_PTR at = 0; at < other->size; ++at)
        string_assign(string_array_at(array, at), string_array_at((MfcArray *)other, at), string_wide);
}

// ---- 雜湊對應 ----

// 字串取樣雜湊：以長度的十分之一加一為步距取字元，依 FNV-1 的乘法與互斥或累積（ANSI 字元帶號擴展）。
// HashKey<LPCWSTR>、CMapStringTo*::HashKey、HashKey<LPCSTR> 與 HashKey<CComBSTR> 共用，桶位與列舉順序因此與 MFC 一致。
static UINT hash_sampled(const void *text, BOOL wide) {
    size_t length = 0;
    if (wide)
        while (((const WCHAR *)text)[length])
            ++length;
    else
        while (((const char *)text)[length])
            ++length;
    UINT hash = 0x811c9dc5u;
    const size_t step = length / 10 + 1;
    for (size_t at = 0; at < length; at += step) {
        const UINT unit = wide ? ((const WCHAR *)text)[at] : (UINT)(int)((const signed char *)text)[at];
        hash = hash * 0x01000193u ^ unit;
    }
    return hash;
}

UINT __attribute__((thiscall)) MfcStringMapHashKey(const MfcMap *map, const WCHAR *key) {
    (void)map;
    if (!key)
        AfxThrowInvalidArgException();
    return hash_sampled(key, TRUE);
}

UINT WINAPI MfcHashKeyString(const WCHAR *key) { return MfcStringMapHashKey(NULL, key); }

static void map_init_table(MfcMap *map, UINT size, BOOL allocate) {
    if (!size)
        AfxThrowInvalidArgException();
    mfc_release(map->table);
    map->table = NULL;
    if (allocate) {
        if (size > SIZE_MAX / sizeof(void *))
            AfxThrowInvalidArgException();
        map->table = mfc_allocate(size * sizeof(void *));
        mfc_zero(map->table, size * sizeof(void *));
    }
    map->table_size = size;
}

void __attribute__((thiscall)) MfcMapInitHashTable(MfcMap *map, UINT size, BOOL allocate) {
    map_init_table(map, size, allocate);
}

static void *map_new_assoc(MfcMap *map, size_t size) {
    if (!map->free) {
        MfcPlex *block = MfcPlexCreate(&map->blocks, (UINT_PTR)map->block_size, size);
        unsigned char *assoc = (unsigned char *)plex_data(block) + (size_t)(map->block_size - 1) * size;
        for (INT_PTR index = map->block_size - 1; index >= 0; --index, assoc -= size) {
            *(void **)assoc = map->free;
            map->free = assoc;
        }
    }
    void *assoc = map->free;
    map->free = *(void **)assoc;
    ++map->count;
    mfc_zero(assoc, size);
    return assoc;
}

// 對應表的區塊大小非正數時改用預設 10，雜湊表預設 17 格。
static MfcMap *map_construct(MfcMap *map, const void *vtable, INT_PTR block_size) {
    *map = (MfcMap){.vtable = vtable, .table_size = 17, .block_size = block_size > 0 ? block_size : 10};
    return map;
}

// 鍵為字串的對應：CMapStringToPtr／CMapStringToOb 用 MfcStringAssoc，CMapStringToString 用 MfcStringPairAssoc。
typedef enum { map_string_pointer, map_string_string } MfcStringMapKind;

static MfcString *string_assoc_key(void *assoc, MfcStringMapKind kind) {
    return kind == map_string_pointer ? &((MfcStringAssoc *)assoc)->key : &((MfcStringPairAssoc *)assoc)->key;
}
static void **string_assoc_next(void *assoc, MfcStringMapKind kind) {
    return kind == map_string_pointer ? (void **)&((MfcStringAssoc *)assoc)->next
                                      : (void **)&((MfcStringPairAssoc *)assoc)->next;
}
static UINT *string_assoc_hash(void *assoc, MfcStringMapKind kind) {
    return kind == map_string_pointer ? &((MfcStringAssoc *)assoc)->hash : &((MfcStringPairAssoc *)assoc)->hash;
}

static void string_map_remove_all(MfcMap *map, MfcStringMapKind kind) {
    if (map->table) {
        for (UINT bucket = 0; bucket < map->table_size; ++bucket)
            for (void *assoc = map->table[bucket]; assoc; assoc = *string_assoc_next(assoc, kind)) {
                MfcStringDestroy(string_assoc_key(assoc, kind));
                if (kind == map_string_string)
                    MfcStringDestroy(&((MfcStringPairAssoc *)assoc)->value);
            }
        mfc_release(map->table);
        map->table = NULL;
    }
    map->count = 0;
    map->free = NULL;
    MfcPlexFreeDataChain(map->blocks);
    map->blocks = NULL;
}

static void *string_map_new_assoc(MfcMap *map, MfcStringMapKind kind) {
    void *assoc = map_new_assoc(map, kind == map_string_pointer ? sizeof(MfcStringAssoc) : sizeof(MfcStringPairAssoc));
    MfcStringInit(string_assoc_key(assoc, kind));
    if (kind == map_string_string)
        MfcStringInit(&((MfcStringPairAssoc *)assoc)->value);
    return assoc;
}

static void string_map_free_assoc(MfcMap *map, void *assoc, MfcStringMapKind kind) {
    MfcStringDestroy(string_assoc_key(assoc, kind));
    if (kind == map_string_string)
        MfcStringDestroy(&((MfcStringPairAssoc *)assoc)->value);
    *string_assoc_next(assoc, kind) = map->free;
    map->free = assoc;
    if (--map->count == 0)
        string_map_remove_all(map, kind);
}

static void *string_map_find(const MfcMap *map, const WCHAR *key, UINT *bucket, UINT *hash, MfcStringMapKind kind) {
    *hash = MfcStringMapHashKey(map, key);
    *bucket = *hash % map->table_size;
    if (!map->table)
        return NULL;
    for (void *assoc = map->table[*bucket]; assoc; assoc = *string_assoc_next(assoc, kind))
        if (*string_assoc_hash(assoc, kind) == *hash && string_compare_pointer(string_assoc_key(assoc, kind), key) == 0)
            return assoc;
    return NULL;
}

static void *string_map_at(MfcMap *map, const WCHAR *key, MfcStringMapKind kind) {
    UINT bucket, hash;
    void *assoc = string_map_find(map, key, &bucket, &hash, kind);
    if (!assoc) {
        if (!map->table)
            map_init_table(map, map->table_size, TRUE);
        assoc = string_map_new_assoc(map, kind);
        *string_assoc_hash(assoc, kind) = hash;
        string_assign_pointer(string_assoc_key(assoc, kind), key);
        *string_assoc_next(assoc, kind) = map->table[bucket];
        map->table[bucket] = assoc;
    }
    return assoc;
}

static BOOL string_map_remove_key(MfcMap *map, const WCHAR *key, MfcStringMapKind kind) {
    if (!map->table)
        return FALSE;
    const UINT hash = MfcStringMapHashKey(map, key);
    void **link = &map->table[hash % map->table_size];
    for (void *assoc = *link; assoc; link = string_assoc_next(assoc, kind), assoc = *link) {
        if (*string_assoc_hash(assoc, kind) == hash && string_compare_pointer(string_assoc_key(assoc, kind), key) == 0) {
            *link = *string_assoc_next(assoc, kind);
            string_map_free_assoc(map, assoc, kind);
            return TRUE;
        }
    }
    return FALSE;
}

static void *string_map_next(const MfcMap *map, POSITION *position, MfcStringMapKind kind) {
    void *assoc = (void *)*position;
    MFC_ENSURE(assoc);
    if (assoc == (void *)MFC_BEFORE_START) {
        assoc = NULL;
        for (UINT bucket = 0; map->table && bucket < map->table_size && !assoc; ++bucket)
            assoc = map->table[bucket];
        MFC_ENSURE(assoc);
    }
    void *next = *string_assoc_next(assoc, kind);
    if (!next)
        for (UINT bucket = *string_assoc_hash(assoc, kind) % map->table_size + 1; bucket < map->table_size && !next; ++bucket)
            next = map->table[bucket];
    *position = (POSITION)next;
    return assoc;
}

void __attribute__((thiscall)) MfcStringMapRemoveAll(MfcMap *map) { string_map_remove_all(map, map_string_pointer); }
void __attribute__((thiscall)) MfcStringStringMapRemoveAll(MfcMap *map) { string_map_remove_all(map, map_string_string); }

MfcStringAssoc *__attribute__((thiscall)) MfcStringMapNewAssoc(MfcMap *map) {
    return string_map_new_assoc(map, map_string_pointer);
}
void __attribute__((thiscall)) MfcStringMapFreeAssoc(MfcMap *map, MfcStringAssoc *assoc) {
    string_map_free_assoc(map, assoc, map_string_pointer);
}
MfcStringAssoc *__attribute__((thiscall)) MfcStringMapGetAssocAt(const MfcMap *map, const WCHAR *key, UINT *bucket, UINT *hash) {
    return string_map_find(map, key, bucket, hash, map_string_pointer);
}
BOOL __attribute__((thiscall)) MfcStringMapLookup(const MfcMap *map, const WCHAR *key, void **value) {
    UINT bucket, hash;
    MfcStringAssoc *assoc = string_map_find(map, key, &bucket, &hash, map_string_pointer);
    if (!assoc)
        return FALSE;
    *value = assoc->value;
    return TRUE;
}
BOOL __attribute__((thiscall)) MfcStringMapLookupKey(const MfcMap *map, const WCHAR *key, const WCHAR **out) {
    UINT bucket, hash;
    MfcStringAssoc *assoc = string_map_find(map, key, &bucket, &hash, map_string_pointer);
    if (!assoc)
        return FALSE;
    *out = assoc->key.characters;
    return TRUE;
}
void **__attribute__((thiscall)) MfcStringMapAt(MfcMap *map, const WCHAR *key) {
    return &((MfcStringAssoc *)string_map_at(map, key, map_string_pointer))->value;
}
void __attribute__((thiscall)) MfcStringMapSetAt(MfcMap *map, const WCHAR *key, void *value) {
    *MfcStringMapAt(map, key) = value;
}
BOOL __attribute__((thiscall)) MfcStringMapRemoveKey(MfcMap *map, const WCHAR *key) {
    return string_map_remove_key(map, key, map_string_pointer);
}
void __attribute__((thiscall)) MfcStringMapGetNextAssoc(const MfcMap *map, POSITION *position, MfcString *key, void **value) {
    MfcStringAssoc *assoc = string_map_next(map, position, map_string_pointer);
    string_assign(key, &assoc->key, string_wide);
    *value = assoc->value;
}

MfcStringPairAssoc *__attribute__((thiscall)) MfcStringStringMapNewAssoc(MfcMap *map, const WCHAR *key) {
    MfcStringPairAssoc *assoc = string_map_new_assoc(map, map_string_string);
    string_assign_pointer(&assoc->key, key);
    return assoc;
}
void __attribute__((thiscall)) MfcStringStringMapFreeAssoc(MfcMap *map, MfcStringPairAssoc *assoc) {
    string_map_free_assoc(map, assoc, map_string_string);
}
MfcStringPairAssoc *__attribute__((thiscall)) MfcStringStringMapGetAssocAt(const MfcMap *map, const WCHAR *key, UINT *bucket, UINT *hash) {
    return string_map_find(map, key, bucket, hash, map_string_string);
}
BOOL __attribute__((thiscall)) MfcStringStringMapLookup(const MfcMap *map, const WCHAR *key, MfcString *value) {
    UINT bucket, hash;
    MfcStringPairAssoc *assoc = string_map_find(map, key, &bucket, &hash, map_string_string);
    if (!assoc)
        return FALSE;
    string_assign(value, &assoc->value, string_wide);
    return TRUE;
}
BOOL __attribute__((thiscall)) MfcStringStringMapLookupKey(const MfcMap *map, const WCHAR *key, const WCHAR **out) {
    UINT bucket, hash;
    MfcStringPairAssoc *assoc = string_map_find(map, key, &bucket, &hash, map_string_string);
    if (!assoc)
        return FALSE;
    *out = assoc->key.characters;
    return TRUE;
}
MfcString *__attribute__((thiscall)) MfcStringStringMapAt(MfcMap *map, const WCHAR *key) {
    return &((MfcStringPairAssoc *)string_map_at(map, key, map_string_string))->value;
}
void __attribute__((thiscall)) MfcStringStringMapSetAt(MfcMap *map, const WCHAR *key, const WCHAR *value) {
    string_assign_pointer(MfcStringStringMapAt(map, key), value);
}
BOOL __attribute__((thiscall)) MfcStringStringMapRemoveKey(MfcMap *map, const WCHAR *key) {
    return string_map_remove_key(map, key, map_string_string);
}
void __attribute__((thiscall)) MfcStringStringMapGetNextAssoc(const MfcMap *map, POSITION *position, MfcString *key, MfcString *value) {
    MfcStringPairAssoc *assoc = string_map_next(map, position, map_string_string);
    string_assign(key, &assoc->key, string_wide);
    string_assign(value, &assoc->value, string_wide);
}
MfcStringPairAssoc *__attribute__((thiscall)) MfcStringStringMapPLookup(MfcMap *map, const WCHAR *key) {
    UINT bucket, hash;
    return string_map_find(map, key, &bucket, &hash, map_string_string);
}
MfcStringPairAssoc *__attribute__((thiscall)) MfcStringStringMapPGetFirstAssoc(MfcMap *map) {
    if (!map->count || !map->table)
        return NULL;
    for (UINT bucket = 0; bucket < map->table_size; ++bucket)
        if (map->table[bucket])
            return map->table[bucket];
    return NULL;
}
MfcStringPairAssoc *__attribute__((thiscall)) MfcStringStringMapPGetNextAssoc(MfcMap *map, const MfcStringPairAssoc *assoc) {
    MFC_ENSURE(map->table && assoc);
    if (assoc->next)
        return assoc->next;
    for (UINT bucket = assoc->hash % map->table_size + 1; bucket < map->table_size; ++bucket)
        if (map->table[bucket])
            return map->table[bucket];
    return NULL;
}

// 鍵為指標或 WORD 的對應：雜湊值為 key >> 4，CAssoc 不保存雜湊值。
typedef enum { map_pointer_key, map_word_key } MfcScalarMapKind;

static UINT scalar_hash(UINT_PTR key) { return (UINT)(key >> 4); }

static UINT_PTR scalar_assoc_key(const void *assoc, MfcScalarMapKind kind) {
    return kind == map_pointer_key ? (UINT_PTR)((const MfcPointerAssoc *)assoc)->key : ((const MfcWordAssoc *)assoc)->key;
}
static void **scalar_assoc_value(void *assoc, MfcScalarMapKind kind) {
    return kind == map_pointer_key ? &((MfcPointerAssoc *)assoc)->value : &((MfcWordAssoc *)assoc)->value;
}

static void scalar_map_remove_all(MfcMap *map) {
    mfc_release(map->table);
    map->table = NULL;
    map->count = 0;
    map->free = NULL;
    MfcPlexFreeDataChain(map->blocks);
    map->blocks = NULL;
}

static void *scalar_map_find(const MfcMap *map, UINT_PTR key, UINT *bucket, UINT *hash, MfcScalarMapKind kind) {
    *hash = scalar_hash(key);
    *bucket = *hash % map->table_size;
    if (!map->table)
        return NULL;
    for (void *assoc = map->table[*bucket]; assoc; assoc = *(void **)assoc)
        if (scalar_assoc_key(assoc, kind) == key)
            return assoc;
    return NULL;
}

static void scalar_map_free_assoc(MfcMap *map, void *assoc) {
    *(void **)assoc = map->free;
    map->free = assoc;
    if (--map->count == 0)
        scalar_map_remove_all(map);
}

static void **scalar_map_at(MfcMap *map, UINT_PTR key, MfcScalarMapKind kind) {
    UINT bucket, hash;
    void *assoc = scalar_map_find(map, key, &bucket, &hash, kind);
    if (!assoc) {
        if (!map->table)
            map_init_table(map, map->table_size, TRUE);
        assoc = map_new_assoc(map, sizeof(MfcPointerAssoc));
        if (kind == map_pointer_key)
            ((MfcPointerAssoc *)assoc)->key = (void *)key;
        else
            ((MfcWordAssoc *)assoc)->key = (WORD)key;
        *(void **)assoc = map->table[bucket];
        map->table[bucket] = assoc;
    }
    return scalar_assoc_value(assoc, kind);
}

static BOOL scalar_map_remove_key(MfcMap *map, UINT_PTR key, MfcScalarMapKind kind) {
    if (!map->table)
        return FALSE;
    void **link = &map->table[scalar_hash(key) % map->table_size];
    for (void *assoc = *link; assoc; link = (void **)assoc, assoc = *link) {
        if (scalar_assoc_key(assoc, kind) == key) {
            *link = *(void **)assoc;
            scalar_map_free_assoc(map, assoc);
            return TRUE;
        }
    }
    return FALSE;
}

static void *scalar_map_next(const MfcMap *map, POSITION *position, MfcScalarMapKind kind) {
    void *assoc = (void *)*position;
    MFC_ENSURE(assoc);
    if (assoc == (void *)MFC_BEFORE_START) {
        assoc = NULL;
        for (UINT bucket = 0; map->table && bucket < map->table_size && !assoc; ++bucket)
            assoc = map->table[bucket];
        MFC_ENSURE(assoc);
    }
    void *next = *(void **)assoc;
    if (!next)
        for (UINT bucket = scalar_hash(scalar_assoc_key(assoc, kind)) % map->table_size + 1;
             bucket < map->table_size && !next; ++bucket)
            next = map->table[bucket];
    *position = (POSITION)next;
    return assoc;
}

void __attribute__((thiscall)) MfcScalarMapRemoveAll(MfcMap *map) { scalar_map_remove_all(map); }
void *__attribute__((thiscall)) MfcScalarMapNewAssoc(MfcMap *map) { return map_new_assoc(map, sizeof(MfcPointerAssoc)); }
void __attribute__((thiscall)) MfcScalarMapFreeAssoc(MfcMap *map, void *assoc) { scalar_map_free_assoc(map, assoc); }

MfcPointerAssoc *__attribute__((thiscall)) MfcPointerMapGetAssocAt(const MfcMap *map, void *key, UINT *bucket, UINT *hash) {
    return scalar_map_find(map, (UINT_PTR)key, bucket, hash, map_pointer_key);
}
BOOL __attribute__((thiscall)) MfcPointerMapLookup(const MfcMap *map, void *key, void **value) {
    UINT bucket, hash;
    MfcPointerAssoc *assoc = scalar_map_find(map, (UINT_PTR)key, &bucket, &hash, map_pointer_key);
    if (!assoc)
        return FALSE;
    *value = assoc->value;
    return TRUE;
}
BOOL __attribute__((thiscall)) MfcPointerWordMapLookup(const MfcMap *map, void *key, WORD *value) {
    UINT bucket, hash;
    MfcPointerAssoc *assoc = scalar_map_find(map, (UINT_PTR)key, &bucket, &hash, map_pointer_key);
    if (!assoc)
        return FALSE;
    *value = (WORD)(UINT_PTR)assoc->value;
    return TRUE;
}
void *__attribute__((thiscall)) MfcPointerMapGetValueAt(const MfcMap *map, void *key) {
    UINT bucket, hash;
    MfcPointerAssoc *assoc = scalar_map_find(map, (UINT_PTR)key, &bucket, &hash, map_pointer_key);
    return assoc ? assoc->value : NULL;
}
void **__attribute__((thiscall)) MfcPointerMapAt(MfcMap *map, void *key) {
    return scalar_map_at(map, (UINT_PTR)key, map_pointer_key);
}
WORD *__attribute__((thiscall)) MfcPointerWordMapAt(MfcMap *map, void *key) {
    return (WORD *)scalar_map_at(map, (UINT_PTR)key, map_pointer_key);
}
BOOL __attribute__((thiscall)) MfcPointerMapRemoveKey(MfcMap *map, void *key) {
    return scalar_map_remove_key(map, (UINT_PTR)key, map_pointer_key);
}
void __attribute__((thiscall)) MfcPointerMapGetNextAssoc(const MfcMap *map, POSITION *position, void **key, void **value) {
    MfcPointerAssoc *assoc = scalar_map_next(map, position, map_pointer_key);
    *key = assoc->key;
    *value = assoc->value;
}
void __attribute__((thiscall)) MfcPointerWordMapGetNextAssoc(const MfcMap *map, POSITION *position, void **key, WORD *value) {
    MfcPointerAssoc *assoc = scalar_map_next(map, position, map_pointer_key);
    *key = assoc->key;
    *value = (WORD)(UINT_PTR)assoc->value;
}

MfcWordAssoc *__attribute__((thiscall)) MfcWordMapGetAssocAt(const MfcMap *map, WORD key, UINT *bucket, UINT *hash) {
    return scalar_map_find(map, key, bucket, hash, map_word_key);
}
BOOL __attribute__((thiscall)) MfcWordMapLookup(const MfcMap *map, WORD key, void **value) {
    UINT bucket, hash;
    MfcWordAssoc *assoc = scalar_map_find(map, key, &bucket, &hash, map_word_key);
    if (!assoc)
        return FALSE;
    *value = assoc->value;
    return TRUE;
}
void **__attribute__((thiscall)) MfcWordMapAt(MfcMap *map, WORD key) { return scalar_map_at(map, key, map_word_key); }
BOOL __attribute__((thiscall)) MfcWordMapRemoveKey(MfcMap *map, WORD key) { return scalar_map_remove_key(map, key, map_word_key); }
void __attribute__((thiscall)) MfcWordMapGetNextAssoc(const MfcMap *map, POSITION *position, WORD *key, void **value) {
    MfcWordAssoc *assoc = scalar_map_next(map, position, map_word_key);
    *key = assoc->key;
    *value = assoc->value;
}
