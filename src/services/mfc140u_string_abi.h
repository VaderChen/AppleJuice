#pragma once
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

typedef struct MfcStringManager MfcStringManager;
typedef struct MfcStringData {
    MfcStringManager *manager;
    int length, capacity;
    LONG refs;
} MfcStringData;

typedef struct MfcStringManagerVtable {
    MfcStringData *(__attribute__((thiscall)) *allocate)(MfcStringManager *, int, int);
    void (__attribute__((thiscall)) *free)(MfcStringManager *, MfcStringData *);
    MfcStringData *(__attribute__((thiscall)) *reallocate)(MfcStringManager *, MfcStringData *, int, int);
    MfcStringData *(__attribute__((thiscall)) *nil)(MfcStringManager *);
    MfcStringManager *(__attribute__((thiscall)) *clone)(MfcStringManager *);
} MfcStringManagerVtable;

struct MfcStringManager { const MfcStringManagerVtable *vtable; };

typedef struct MfcString { void *characters; } MfcString;

_Static_assert(sizeof(MfcString) == 4, "x86 CStringT");
_Static_assert(sizeof(MfcStringData) == 16 && offsetof(MfcStringData, refs) == 12, "x86 CStringData");
_Static_assert(sizeof(MfcStringManagerVtable) == 20 && offsetof(MfcStringManagerVtable, nil) == 12, "x86 IAtlStringMgr");
