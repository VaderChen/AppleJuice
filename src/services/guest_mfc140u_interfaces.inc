#include <stdlib.h>
#include <olectl.h>

static const GUID mfc_iid_unknown = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID mfc_iid_enum_connection_points = {0xb196b285, 0xbab4, 0x101a,
                                                   {0xb6, 0x9c, 0x00, 0xaa, 0x00, 0x34, 0x1d, 0x07}};

const MfcInterfaceMap *WINAPI MfcCommandTargetThisInterfaceMap(void) {
    static const GUID dispatch_id = {0x00020400, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
    static const MfcInterfaceMapEntry entries[] = {{&dispatch_id, offsetof(MfcCommandTarget, dispatch)}, {NULL, -1}};
    static const MfcInterfaceMap map = {NULL, entries};
    return &map;
}

const MfcInterfaceMap *__attribute__((thiscall)) MfcCommandTargetInterfaceMap(const void *object) {
    (void)object;
    return MfcCommandTargetThisInterfaceMap();
}

const MfcInterfaceMap *WINAPI MfcWindowThisInterfaceMap(void) {
    static const MfcInterfaceMapEntry entries[] = {{NULL, -1}};
    static const MfcInterfaceMap map = {MfcCommandTargetThisInterfaceMap, entries};
    return &map;
}

const MfcInterfaceMap *__attribute__((thiscall)) MfcWindowInterfaceMap(const void *object) {
    (void)object;
    return MfcWindowThisInterfaceMap();
}

const MfcConnectionMap *WINAPI MfcCommandTargetThisConnectionMap(void) {
    static const MfcInterfaceMapEntry entries[] = {{NULL, -1}};
    static const MfcConnectionMap map = {NULL, entries};
    return &map;
}

const MfcConnectionMap *__attribute__((thiscall)) MfcCommandTargetConnectionMap(const void *object) {
    (void)object;
    return MfcCommandTargetThisConnectionMap();
}

const MfcOleCommandMap *WINAPI MfcCommandTargetThisOleCommandMap(void) {
    static const MfcOleCommandEntry entries[] = {{NULL, (DWORD)-1, 0}};
    static const MfcOleCommandMap map = {NULL, entries};
    return &map;
}

const MfcOleCommandMap *__attribute__((thiscall)) MfcCommandTargetOleCommandMap(const void *object) {
    (void)object;
    return MfcCommandTargetThisOleCommandMap();
}

const MfcDispatchMap *WINAPI MfcCommandTargetThisDispatchMap(void) {
    static UINT count = UINT_MAX;
    static DWORD stock_properties = UINT32_MAX;
    static const MfcDispatchEntry entries[] = {{.id = DISPID_UNKNOWN, .offset = -1}};
    static const MfcDispatchMap map = {NULL, entries, &count, &stock_properties};
    return &map;
}

const MfcDispatchMap *__attribute__((thiscall)) MfcCommandTargetDispatchMap(const void *object) {
    (void)object;
    return MfcCommandTargetThisDispatchMap();
}

const MfcEventSinkMap *WINAPI MfcCommandTargetThisEventSinkMap(void) {
    static UINT count = UINT_MAX;
    static const MfcEventSinkEntry entries[] = {
        {.dispatch = {.id = DISPID_UNKNOWN, .offset = -1}, .first_id = UINT_MAX, .last_id = UINT_MAX},
    };
    static const MfcEventSinkMap map = {NULL, entries, &count};
    return &map;
}

const MfcEventSinkMap *__attribute__((thiscall)) MfcCommandTargetEventSinkMap(const void *object) {
    (void)object;
    return MfcCommandTargetThisEventSinkMap();
}

// 基底類別只從介面表與連線點表提供項目。衍生類別可覆寫這些擴充點。
IUnknown *__attribute__((thiscall)) MfcCommandTargetInterfaceHook(MfcCommandTarget *target, const GUID *id) {
    (void)target;
    (void)id;
    return NULL;
}

IConnectionPoint *__attribute__((thiscall)) MfcCommandTargetConnectionHook(MfcCommandTarget *target, const GUID *id) {
    (void)target;
    (void)id;
    return NULL;
}

BOOL __attribute__((thiscall)) MfcCommandTargetExtraConnectionPoints(MfcCommandTarget *target, MfcPointerArray *points) {
    (void)target;
    (void)points;
    return FALSE;
}

BOOL __attribute__((thiscall)) MfcCommandTargetCreateAggregates(MfcCommandTarget *target) {
    (void)target;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcCommandTargetIsInvokeAllowed(const void *target, DISPID id) {
    (void)target;
    (void)id;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcCommandTargetGetDispatchIid(const void *target, GUID *id) {
    (void)target;
    (void)id;
    return FALSE;
}

UINT __attribute__((thiscall)) MfcCommandTargetTypeInfoCount(const void *target) {
    (void)target;
    return 0;
}

MfcTypeLibraryCache *__attribute__((thiscall)) MfcCommandTargetGetTypeCache(MfcCommandTarget *target) {
    (void)target;
    return NULL;
}

HRESULT __attribute__((thiscall)) MfcCommandTargetGetTypeLibrary(MfcCommandTarget *target, LCID locale, ITypeLib **lib) {
    (void)target;
    (void)locale;
    (void)lib;
    return TYPE_E_CANTLOADLIBRARY;
}

MfcCommandTarget *__attribute__((thiscall)) MfcCommandTargetInit(MfcCommandTarget *target) {
    target->refs = 1;
    target->outer = NULL;
    target->inner.lpVtbl = NULL;
    target->dispatch.lpVtbl = NULL;
    target->result_expected = TRUE;
    target->connections.lpVtbl = NULL;
    target->module = AfxGetModuleState();
    return target;
}

void __attribute__((thiscall)) MfcCommandTargetDestroy(MfcCommandTarget *target) {
    if (target->dispatch.lpVtbl) {
        typedef struct {
            IDispatchVtbl com;
            void (__attribute__((thiscall)) *disconnect)(IDispatch *);
        } MfcDispatchPartVtable;
        const MfcDispatchPartVtable *table = (const MfcDispatchPartVtable *)target->dispatch.lpVtbl;
        table->disconnect(&target->dispatch);
    }
    target->module = NULL;
}

static const MfcInterfaceMap *target_interface_map(const MfcCommandTarget *target) {
    return target->vtable->interface_map ? target->vtable->interface_map(target) : MfcCommandTargetThisInterfaceMap();
}

IUnknown *__attribute__((thiscall)) MfcCommandTargetGetInterface(MfcCommandTarget *target, const GUID *id) {
    if (!id)
        return NULL;
    if (target->vtable->get_interface_hook) {
        IUnknown *iface = target->vtable->get_interface_hook(target, id);
        if (iface)
            return iface;
    }
    const BOOL identity = IsEqualGUID(id, &mfc_iid_unknown);
    for (const MfcInterfaceMap *map = target_interface_map(target); map; map = map->base ? map->base() : NULL) {
        for (const MfcInterfaceMapEntry *entry = map->entries; entry->id; ++entry) {
            if (identity || IsEqualGUID(id, entry->id)) {
                IUnknown *iface = (IUnknown *)((BYTE *)target + entry->offset);
                if (iface->lpVtbl)
                    return iface;
            }
        }
    }
    return NULL;
}

IUnknown *__attribute__((thiscall)) MfcCommandTargetQueryAggregates(MfcCommandTarget *target, const GUID *id) {
    if (!id)
        return NULL;
    for (const MfcInterfaceMap *map = target_interface_map(target); map; map = map->base ? map->base() : NULL) {
        const MfcInterfaceMapEntry *entry = map->entries;
        while (entry->id)
            ++entry;
        for (; entry->offset != -1; ++entry) {
            IUnknown *aggregate = *(IUnknown **)((BYTE *)target + entry->offset);
            IUnknown *iface = NULL;
            if (aggregate && aggregate->lpVtbl->QueryInterface(aggregate, id, (void **)&iface) == S_OK && iface)
                return iface;
        }
    }
    return NULL;
}

HRESULT __attribute__((thiscall)) MfcCommandTargetInternalQuery(MfcCommandTarget *target, const GUID *id, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!id)
        return E_POINTER;
    IUnknown *iface = MfcCommandTargetGetInterface(target, id);
    if (iface)
        MfcCommandTargetExternalAddRef(target);
    else
        iface = MfcCommandTargetQueryAggregates(target, id);
    *out = iface;
    return iface ? S_OK : E_NOINTERFACE;
}

HRESULT __attribute__((thiscall)) MfcCommandTargetExternalQuery(MfcCommandTarget *target, const GUID *id, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!id)
        return E_POINTER;
    IUnknown *outer = target->outer;
    return outer ? outer->lpVtbl->QueryInterface(outer, id, out) : MfcCommandTargetInternalQuery(target, id, out);
}

IUnknown *__attribute__((thiscall)) MfcCommandTargetGetControllingUnknown(MfcCommandTarget *target) {
    return target->outer ? target->outer : MfcCommandTargetGetInterface(target, &mfc_iid_unknown);
}

void __attribute__((thiscall)) MfcCommandTargetExternalDisconnect(MfcCommandTarget *target) {
    if (InterlockedCompareExchange(&target->refs, 0, 0)) {
        IUnknown *iface = MfcCommandTargetGetInterface(target, &mfc_iid_unknown);
        InterlockedIncrement(&target->refs);
        if (iface)
            CoDisconnectObject(iface, 0);
        InterlockedExchange(&target->refs, 0);
    }
}

static MfcCommandTarget *target_from_inner(IUnknown *inner) {
    return CONTAINING_RECORD(inner, MfcCommandTarget, inner);
}

static ULONG WINAPI inner_add_ref(IUnknown *inner) {
    return (ULONG)InterlockedIncrement(&target_from_inner(inner)->refs);
}

static ULONG WINAPI inner_release(IUnknown *inner) {
    MfcCommandTarget *target = target_from_inner(inner);
    MfcStateScope scope;
    MfcMaintainState(&scope, target->module);
    const ULONG refs = MfcCommandTargetInternalRelease(target);
    MfcRestoreState(&scope);
    return refs;
}

static HRESULT WINAPI inner_query(IUnknown *inner, REFIID id, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!id)
        return E_POINTER;
    if (!IsEqualGUID(id, &mfc_iid_unknown))
        return MfcCommandTargetInternalQuery(target_from_inner(inner), id, out);
    inner_add_ref(inner);
    *out = inner;
    return S_OK;
}

void __attribute__((thiscall)) MfcCommandTargetEnableAggregation(MfcCommandTarget *target) {
    static IUnknownVtbl table = {inner_query, inner_add_ref, inner_release};
    target->inner.lpVtbl = &table;
}

static const MfcConnectionMap *target_connection_map(MfcCommandTarget *target) {
    return target->vtable->connection_map ? target->vtable->connection_map(target) : MfcCommandTargetThisConnectionMap();
}

static IConnectionPoint *mapped_connection_point(MfcCommandTarget *target, const MfcInterfaceMapEntry *entry) {
    // CONNECTION_PART 的位移指向 CConnectionPoint，COM 部件位於該物件的 44 位元組處。
    return (IConnectionPoint *)((BYTE *)target + entry->offset + 44);
}

static MfcCommandTarget *target_from_container(IConnectionPointContainer *container) {
    return CONTAINING_RECORD(container, MfcCommandTarget, connections);
}

ULONG WINAPI MfcConnectionContainerAddRef(IConnectionPointContainer *container) {
    return MfcCommandTargetExternalAddRef(target_from_container(container));
}

ULONG WINAPI MfcConnectionContainerRelease(IConnectionPointContainer *container) {
    return MfcCommandTargetExternalRelease(target_from_container(container));
}

HRESULT WINAPI MfcConnectionContainerQuery(IConnectionPointContainer *container, REFIID id, void **out) {
    return MfcCommandTargetExternalQuery(target_from_container(container), id, out);
}

HRESULT WINAPI MfcConnectionContainerFind(IConnectionPointContainer *container, REFIID id, IConnectionPoint **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!id)
        return E_POINTER;
    MfcCommandTarget *target = target_from_container(container);
    IConnectionPoint *point = target->vtable->get_connection_hook ? target->vtable->get_connection_hook(target, id) : NULL;
    if (point) {
        point->lpVtbl->AddRef(point);
        *out = point;
        return S_OK;
    }
    for (const MfcConnectionMap *map = target_connection_map(target); map; map = map->base ? map->base() : NULL) {
        for (const MfcInterfaceMapEntry *entry = map->entries; entry->id; ++entry) {
            if (IsEqualGUID(id, entry->id)) {
                point = mapped_connection_point(target, entry);
                point->lpVtbl->AddRef(point);
                *out = point;
                return S_OK;
            }
        }
    }
    return CONNECT_E_NOCONNECTION;
}

typedef struct MfcConnectionEnumerator {
    IEnumConnectionPoints iface;
    volatile LONG refs;
    ULONG cursor, count, capacity;
    IConnectionPoint **items;
} MfcConnectionEnumerator;

static IEnumConnectionPointsVtbl connection_enumerator_vtable;

static MfcConnectionEnumerator *new_connection_enumerator(void) {
    MfcConnectionEnumerator *enumerator = HeapAlloc(state_heap, HEAP_ZERO_MEMORY, sizeof(*enumerator));
    if (enumerator) {
        enumerator->iface.lpVtbl = &connection_enumerator_vtable;
        enumerator->refs = 1;
    }
    return enumerator;
}

static BOOL append_enumerated_point(MfcConnectionEnumerator *enumerator, IConnectionPoint *point) {
    if (enumerator->count == enumerator->capacity) {
        const ULONG capacity = enumerator->capacity ? enumerator->capacity * 2 : 4;
        if (capacity <= enumerator->count || capacity > SIZE_MAX / sizeof(*enumerator->items))
            return FALSE;
        const SIZE_T bytes = capacity * sizeof(*enumerator->items);
        void *items = enumerator->items ? HeapReAlloc(state_heap, 0, enumerator->items, bytes)
                                       : HeapAlloc(state_heap, 0, bytes);
        if (!items)
            return FALSE;
        enumerator->items = items;
        enumerator->capacity = capacity;
    }
    point->lpVtbl->AddRef(point);
    enumerator->items[enumerator->count++] = point;
    return TRUE;
}

static ULONG WINAPI connection_enum_add_ref(IEnumConnectionPoints *value) {
    return (ULONG)InterlockedIncrement(&((MfcConnectionEnumerator *)value)->refs);
}

static ULONG WINAPI connection_enum_release(IEnumConnectionPoints *value) {
    MfcConnectionEnumerator *enumerator = (MfcConnectionEnumerator *)value;
    const ULONG refs = (ULONG)InterlockedDecrement(&enumerator->refs);
    if (!refs) {
        for (ULONG index = 0; index < enumerator->count; ++index) {
            IConnectionPoint *point = enumerator->items[index];
            point->lpVtbl->Release(point);
        }
        if (enumerator->items)
            HeapFree(state_heap, 0, enumerator->items);
        HeapFree(state_heap, 0, enumerator);
    }
    return refs;
}

static HRESULT WINAPI connection_enum_query(IEnumConnectionPoints *value, REFIID id, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!id)
        return E_POINTER;
    if (!IsEqualGUID(id, &mfc_iid_unknown) && !IsEqualGUID(id, &mfc_iid_enum_connection_points))
        return E_NOINTERFACE;
    connection_enum_add_ref(value);
    *out = value;
    return S_OK;
}

static ULONG consume_enumerated_points(MfcConnectionEnumerator *enumerator, ULONG requested) {
    const ULONG remaining = enumerator->count - enumerator->cursor;
    const ULONG amount = requested < remaining ? requested : remaining;
    enumerator->cursor += amount;
    return amount;
}

static HRESULT WINAPI connection_enum_next(IEnumConnectionPoints *value, ULONG requested, IConnectionPoint **out,
                                            ULONG *fetched) {
    if (fetched)
        *fetched = 0;
    if ((requested && !out) || (!fetched && requested != 1))
        return E_POINTER;
    MfcConnectionEnumerator *enumerator = (MfcConnectionEnumerator *)value;
    const ULONG start = enumerator->cursor;
    const ULONG amount = consume_enumerated_points(enumerator, requested);
    for (ULONG i = 0; i < amount; ++i) {
        IConnectionPoint *point = enumerator->items[start + i];
        point->lpVtbl->AddRef(point);
        out[i] = point;
    }
    if (fetched)
        *fetched = amount;
    return amount == requested ? S_OK : S_FALSE;
}

static HRESULT WINAPI connection_enum_skip(IEnumConnectionPoints *value, ULONG requested) {
    return consume_enumerated_points((MfcConnectionEnumerator *)value, requested) == requested ? S_OK : S_FALSE;
}

static HRESULT WINAPI connection_enum_reset(IEnumConnectionPoints *value) {
    ((MfcConnectionEnumerator *)value)->cursor = 0;
    return S_OK;
}

static HRESULT WINAPI connection_enum_clone(IEnumConnectionPoints *value, IEnumConnectionPoints **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    MfcConnectionEnumerator *source = (MfcConnectionEnumerator *)value;
    MfcConnectionEnumerator *clone = new_connection_enumerator();
    if (!clone)
        return E_OUTOFMEMORY;
    for (ULONG i = 0; i < source->count; ++i) {
        if (!append_enumerated_point(clone, source->items[i])) {
            connection_enum_release(&clone->iface);
            return E_OUTOFMEMORY;
        }
    }
    clone->cursor = source->cursor;
    *out = &clone->iface;
    return S_OK;
}

static IEnumConnectionPointsVtbl connection_enumerator_vtable = {
    connection_enum_query, connection_enum_add_ref, connection_enum_release,
    connection_enum_next, connection_enum_skip, connection_enum_reset, connection_enum_clone,
};

HRESULT WINAPI MfcConnectionContainerEnum(IConnectionPointContainer *container, IEnumConnectionPoints **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    MfcCommandTarget *target = target_from_container(container);
    MfcConnectionEnumerator *enumerator = new_connection_enumerator();
    if (!enumerator)
        return E_OUTOFMEMORY;

    MfcPointerArray extra = {0};
    BOOL complete = TRUE;
    if (target->vtable->extra_connection_points && target->vtable->extra_connection_points(target, &extra)) {
        for (INT_PTR index = 0; complete && index < extra.count; ++index)
            complete = append_enumerated_point(enumerator, extra.items[index]);
    }
    free(extra.items);
    for (const MfcConnectionMap *map = target_connection_map(target); complete && map; map = map->base ? map->base() : NULL) {
        for (const MfcInterfaceMapEntry *entry = map->entries; complete && entry->id; ++entry)
            complete = append_enumerated_point(enumerator, mapped_connection_point(target, entry));
    }
    if (!complete) {
        connection_enum_release(&enumerator->iface);
        return E_OUTOFMEMORY;
    }
    *out = &enumerator->iface;
    return S_OK;
}

void __attribute__((thiscall)) MfcCommandTargetEnableConnections(MfcCommandTarget *target) {
    static IConnectionPointContainerVtbl table = {
        MfcConnectionContainerQuery, MfcConnectionContainerAddRef, MfcConnectionContainerRelease,
        MfcConnectionContainerEnum, MfcConnectionContainerFind,
    };
    target->connections.lpVtbl = &table;
}

BOOL __attribute__((thiscall)) MfcCommandTargetOnCmdMsg(void *, UINT, int, void *, MfcCommandHandlerInfo *);

#define MFC_COMMAND_TARGET_DEFAULT_COM_METHODS \
    .on_command_message = MfcCommandTargetOnCmdMsg, MFC_COMMAND_TARGET_COM_METHODS
// 不含 OnCmdMsg 的 CCmdTarget COM 方法，供覆寫 OnCmdMsg 的衍生類別使用。
#define MFC_COMMAND_TARGET_COM_METHODS \
    .is_invoke_allowed = MfcCommandTargetIsInvokeAllowed, .get_dispatch_iid = MfcCommandTargetGetDispatchIid, \
    .get_type_info_count = MfcCommandTargetTypeInfoCount, .get_type_cache = MfcCommandTargetGetTypeCache, \
    .get_type_library = MfcCommandTargetGetTypeLibrary, .command_map = MfcCommandTargetOleCommandMap, \
    .dispatch_map = MfcCommandTargetDispatchMap, .connection_map = MfcCommandTargetConnectionMap, \
    .event_sink_map = MfcCommandTargetEventSinkMap, .create_aggregates = MfcCommandTargetCreateAggregates, \
    .get_interface_hook = MfcCommandTargetInterfaceHook, .extra_connection_points = MfcCommandTargetExtraConnectionPoints, \
    .get_connection_hook = MfcCommandTargetConnectionHook
