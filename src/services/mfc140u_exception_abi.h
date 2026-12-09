#pragma once
#include "mfc140u_state_abi.h"

typedef struct MfcException MfcException;
typedef struct MfcRuntimeClass {
    const char *name;
    int object_size;
    UINT schema;
    void *(__cdecl *create)(void);
    const struct MfcRuntimeClass *(__cdecl *get_base)(void);
    struct MfcRuntimeClass *next;
    const void *registration;
} MfcRuntimeClass;

typedef struct MfcExceptionVtable {
    const MfcRuntimeClass *(__attribute__((thiscall)) *runtime_class)(const MfcException *);
    MfcException *(__attribute__((thiscall)) *destroy)(MfcException *, UINT);
    void (__attribute__((thiscall)) *serialize)(MfcException *, void *);
    void (__attribute__((thiscall)) *assert_valid)(const MfcException *);
    void (__attribute__((thiscall)) *dump)(const MfcException *, void *);
    BOOL (__attribute__((thiscall)) *get_message)(const MfcException *, WCHAR *, UINT, UINT *);
    BOOL (__attribute__((thiscall)) *get_message_const)(const MfcException *, WCHAR *, UINT, UINT *);
    int (__attribute__((thiscall)) *report_error)(MfcException *, UINT, UINT);
} MfcExceptionVtable;

struct MfcException { const MfcExceptionVtable *vtable; BOOL auto_delete; };

_Static_assert(sizeof(MfcRuntimeClass) == 28 && sizeof(MfcException) == 8, "x86 MFC 類別與例外");
_Static_assert(offsetof(MfcExceptionVtable, report_error) == 28, "MFC ReportError slot");
