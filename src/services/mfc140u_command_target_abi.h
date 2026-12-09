#pragma once
#include <stddef.h>
#include <oaidl.h>
#include <ocidl.h>
#include "mfc140u_state_abi.h"

typedef struct MfcCommandTarget MfcCommandTarget;
typedef struct MfcRuntimeClass MfcRuntimeClass;
typedef struct MfcMessageMap MfcMessageMap;
typedef struct MfcInterfaceMap MfcInterfaceMap;

typedef struct MfcInterfaceMapEntry {
    const GUID *id;
    LONG offset;
} MfcInterfaceMapEntry;

struct MfcInterfaceMap {
    const MfcInterfaceMap * (WINAPI *base)(void);
    const MfcInterfaceMapEntry *entries;
};

typedef struct MfcConnectionMap MfcConnectionMap;
struct MfcConnectionMap {
    const MfcConnectionMap * (WINAPI *base)(void);
    const MfcInterfaceMapEntry *entries;
};

typedef struct MfcOleCommandEntry {
    const GUID *group;
    DWORD ole_id, command_id;
} MfcOleCommandEntry;

typedef struct MfcOleCommandMap MfcOleCommandMap;
struct MfcOleCommandMap {
    const MfcOleCommandMap * (WINAPI *base)(void);
    const MfcOleCommandEntry *entries;
};

typedef struct MfcDispatchEntry {
    LPCWSTR name;
    DISPID id;
    const BYTE *parameters;
    VARTYPE type;
    const void *get, *set;
    LONG offset;
    UINT flags;
} MfcDispatchEntry;

typedef struct MfcDispatchMap MfcDispatchMap;
struct MfcDispatchMap {
    const MfcDispatchMap * (WINAPI *base)(void);
    const MfcDispatchEntry *entries;
    UINT *entry_count;
    DWORD *stock_property_mask;
};

typedef struct MfcEventSinkEntry {
    MfcDispatchEntry dispatch;
    UINT first_id, last_id;
} MfcEventSinkEntry;

typedef struct MfcEventSinkMap MfcEventSinkMap;
struct MfcEventSinkMap {
    const MfcEventSinkMap * (WINAPI *base)(void);
    const MfcEventSinkEntry *entries;
    UINT *entry_count;
};

typedef struct MfcPointerArray {
    const void *vtable;
    void **items;
    INT_PTR count, capacity, growth;
} MfcPointerArray;

typedef struct MfcTypeLibraryCache {
    void *reserved;
    LCID locale;
    ITypeLib *library;
    GUID type_id;
    ITypeInfo *type_info;
    LONG locks;
} MfcTypeLibraryCache;

typedef void (__attribute__((thiscall)) *MfcFinalRelease)(void *);

// AFX_CMDHANDLERINFO：OnCmdMsg 只查詢處理者時回填目標與成員函式指標（單一繼承，4 位元組）。
typedef struct MfcCommandHandlerInfo {
    MfcCommandTarget *target;
    const void *method;
} MfcCommandHandlerInfo;

typedef BOOL (__attribute__((thiscall)) *MfcCommandMessage)(void *, UINT, int, void *, MfcCommandHandlerInfo *);

// CObject::Serialize／AssertValid／Dump 之後是 CCmdTarget::OnCmdMsg（第 5 槽）。
#define MFC_COMMAND_TARGET_OBJECT_SLOTS \
    void *object_slots[3]; \
    MfcCommandMessage on_command_message

#define MFC_COMMAND_TARGET_COM_SLOTS \
    BOOL (__attribute__((thiscall)) *is_invoke_allowed)(const void *, DISPID); \
    BOOL (__attribute__((thiscall)) *get_dispatch_iid)(const void *, GUID *); \
    UINT (__attribute__((thiscall)) *get_type_info_count)(const void *); \
    MfcTypeLibraryCache *(__attribute__((thiscall)) *get_type_cache)(MfcCommandTarget *); \
    HRESULT (__attribute__((thiscall)) *get_type_library)(MfcCommandTarget *, LCID, ITypeLib **); \
    const MfcMessageMap *(__attribute__((thiscall)) *message_map)(const void *); \
    const MfcOleCommandMap *(__attribute__((thiscall)) *command_map)(const void *); \
    const MfcDispatchMap *(__attribute__((thiscall)) *dispatch_map)(const void *); \
    const MfcConnectionMap *(__attribute__((thiscall)) *connection_map)(const void *); \
    const MfcInterfaceMap *(__attribute__((thiscall)) *interface_map)(const void *); \
    const MfcEventSinkMap *(__attribute__((thiscall)) *event_sink_map)(const void *); \
    BOOL (__attribute__((thiscall)) *create_aggregates)(MfcCommandTarget *); \
    IUnknown *(__attribute__((thiscall)) *get_interface_hook)(MfcCommandTarget *, const GUID *); \
    BOOL (__attribute__((thiscall)) *extra_connection_points)(MfcCommandTarget *, MfcPointerArray *); \
    IConnectionPoint *(__attribute__((thiscall)) *get_connection_hook)(MfcCommandTarget *, const GUID *)

typedef struct MfcCommandTargetVtable {
    const void *runtime_class;
    void *(__attribute__((thiscall)) *destroy)(MfcCommandTarget *, UINT);
    MFC_COMMAND_TARGET_OBJECT_SLOTS;
    MfcFinalRelease on_final_release;
    MFC_COMMAND_TARGET_COM_SLOTS;
} MfcCommandTargetVtable;

struct MfcCommandTarget {
    const MfcCommandTargetVtable *vtable;
    volatile LONG refs;
    IUnknown *outer;
    IUnknown inner;
    IDispatch dispatch;
    BOOL result_expected;
    IConnectionPointContainer connections;
    MfcModuleState *module;
};

_Static_assert(sizeof(MfcCommandTarget) == 32 && offsetof(MfcCommandTarget, outer) == 8 &&
               offsetof(MfcCommandTarget, inner) == 12 && offsetof(MfcCommandTarget, dispatch) == 16 &&
               offsetof(MfcCommandTarget, connections) == 24 &&
               offsetof(MfcCommandTarget, module) == 28, "x86 CCmdTarget");
_Static_assert(sizeof(MfcCommandHandlerInfo) == 8, "x86 AFX_CMDHANDLERINFO");
_Static_assert(offsetof(MfcCommandTargetVtable, on_command_message) == 20 &&
               offsetof(MfcCommandTargetVtable, on_final_release) == 24 &&
               offsetof(MfcCommandTargetVtable, get_type_cache) == 40 &&
               offsetof(MfcCommandTargetVtable, get_type_library) == 44 &&
               offsetof(MfcCommandTargetVtable, interface_map) == 64 &&
               offsetof(MfcCommandTargetVtable, get_connection_hook) == 84, "CCmdTarget COM slots");
_Static_assert(sizeof(MfcPointerArray) == 20 && offsetof(MfcPointerArray, count) == 8, "x86 CPtrArray");
_Static_assert(sizeof(MfcInterfaceMapEntry) == 8 && sizeof(MfcInterfaceMap) == 8, "x86 MFC interface maps");
_Static_assert(sizeof(MfcOleCommandEntry) == 12 && sizeof(MfcDispatchEntry) == 32 &&
               offsetof(MfcDispatchEntry, offset) == 24 && sizeof(MfcEventSinkEntry) == 40, "x86 MFC automation maps");
_Static_assert(sizeof(MfcTypeLibraryCache) == 36 && offsetof(MfcTypeLibraryCache, library) == 8 &&
               offsetof(MfcTypeLibraryCache, type_info) == 28 &&
               offsetof(MfcTypeLibraryCache, locks) == 32, "x86 CTypeLibCache");
