#pragma once
#include "mfc140u_string_abi.h"

// MFC 集合類別的 x86 版面。客體 inline 的 GetAt／GetNext／GetCount 直接讀這些欄位。
typedef struct MfcPositionTag *POSITION; // MFC 的不透明 __POSITION*。

typedef struct MfcPlex {
    struct MfcPlex *next;
    DWORD reserved; // x86 以 8 位元組對齊資料區。
} MfcPlex;

typedef struct MfcListNode {
    struct MfcListNode *next, *previous;
    void *data; // CObList／CPtrList 為指標，CStringList 為 CString。
} MfcListNode;

typedef struct MfcList {
    const void *vtable;
    MfcListNode *head, *tail;
    INT_PTR count;
    MfcListNode *free;
    MfcPlex *blocks;
    INT_PTR block_size;
} MfcList;

typedef struct MfcArray {
    const void *vtable;
    void *data;
    INT_PTR size, max_size, grow_by;
} MfcArray;

// CMapStringToPtr／CMapStringToOb 的 CAssoc。
typedef struct MfcStringAssoc {
    struct MfcStringAssoc *next;
    UINT hash;
    MfcString key;
    void *value;
} MfcStringAssoc;

// CMapStringToString 的 CAssoc 由 CPair 衍生，key／value 在前。
typedef struct MfcStringPairAssoc {
    MfcString key, value;
    struct MfcStringPairAssoc *next;
    UINT hash;
} MfcStringPairAssoc;

// CMapPtrToPtr／CMapPtrToWord：key 在 value 前。
typedef struct MfcPointerAssoc {
    struct MfcPointerAssoc *next;
    void *key;
    void *value; // CMapPtrToWord 只用低 16 位元。
} MfcPointerAssoc;

// CMapWordToPtr／CMapWordToOb：value 在 key 前。
typedef struct MfcWordAssoc {
    struct MfcWordAssoc *next;
    void *value;
    WORD key;
} MfcWordAssoc;

typedef struct MfcMap {
    const void *vtable;
    void **table;
    UINT table_size;
    INT_PTR count;
    void *free;
    MfcPlex *blocks;
    INT_PTR block_size;
} MfcMap;

_Static_assert(sizeof(MfcPlex) == 8, "x86 CPlex");
_Static_assert(sizeof(MfcList) == 28 && sizeof(MfcListNode) == 12, "x86 CObList");
_Static_assert(sizeof(MfcArray) == 20, "x86 CDWordArray");
_Static_assert(sizeof(MfcStringAssoc) == 16 && offsetof(MfcStringAssoc, key) == 8, "x86 CMapStringToPtr::CAssoc");
_Static_assert(sizeof(MfcStringPairAssoc) == 16 && offsetof(MfcStringPairAssoc, next) == 8,
               "x86 CMapStringToString::CAssoc");
_Static_assert(sizeof(MfcPointerAssoc) == 12 && sizeof(MfcWordAssoc) == 12, "x86 指標／WORD 對應");
_Static_assert(sizeof(MfcMap) == 28 && offsetof(MfcMap, block_size) == 24, "x86 CMapStringToPtr");
