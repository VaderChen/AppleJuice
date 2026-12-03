/* COM 與 WinRT 介面常駐客體。底層串流、沙箱檔案與跨 apartment 派送均沿用系統服務。 */
#include "guest_winrt_streams.h"
#include "guest_winrt_ftm.h"
#include "guest_winrt_stream_iids.inc"

static void *alloc_zero(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
static void dispose_memory(void *p) {
    if (p)
        HeapFree(GetProcessHeap(), 0, p);
}
static BOOL equal_iid(REFIID a, REFIID b) { return a && !__builtin_memcmp(a, b, sizeof(GUID)); }
static volatile LONG objects;
typedef struct Object Object;
typedef struct {
    const void *vtable;
    Object *owner;
} View;
typedef struct {
    const GUID *iid;
    const void *vtable;
} Binding;
struct Object {
    View view[4];
    volatile LONG refs;
    const Binding *bindings;
    unsigned count, inspectable_count;
    const WCHAR *name;
    void (*destroy)(Object *);
    IUnknown *marshal;
};
static Object *owner(const void *view) { return ((const View *)view)->owner; }
static void init_object(Object *o, const Binding *bindings, unsigned count, unsigned inspectable_count,
                        const WCHAR *name, void (*destroy)(Object *)) {
    o->refs = 1;
    o->bindings = bindings;
    o->count = count;
    o->inspectable_count = inspectable_count;
    o->name = name;
    o->destroy = destroy;
    o->marshal = (IUnknown *)(uintptr_t)-1;
    for (unsigned i = 0; i < count; ++i)
        o->view[i] = (View){bindings[i].vtable, o};
    InterlockedIncrement(&objects);
}
static ULONG retain(Object *o) { return InterlockedIncrement(&o->refs); }
static ULONG drop(Object *o) {
    ULONG refs = InterlockedDecrement(&o->refs);
    if (!refs) {
        if (o->marshal && o->marshal != (IUnknown *)(uintptr_t)-1)
            IUnknown_Release(o->marshal);
        if (o->destroy)
            o->destroy(o);
        dispose_memory(o);
        InterlockedDecrement(&objects);
    }
    return refs;
}
static HRESULT query(Object *o, REFIID iid, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!iid)
        return E_INVALIDARG;
    if (equal_iid(iid, &IID_IUnknown) || (o->inspectable_count && equal_iid(iid, &stream_inspectable)) ||
        (o->inspectable_count && equal_iid(iid, &IID_IAgileObject)))
        *out = &o->view[0];
    else if (o->inspectable_count && equal_iid(iid, &IID_IMarshal))
        return winrt_query_ftm((IUnknown *)&o->view[0], &o->marshal, iid, out);
    else
        for (unsigned i = 0; i < o->count; ++i)
            if (equal_iid(iid, o->bindings[i].iid)) {
                *out = &o->view[i];
                break;
            }
    if (!*out)
        return E_NOINTERFACE;
    retain(o);
    return S_OK;
}
static HRESULT object_iids(Object *o, ULONG *count, IID **out) {
    if (!count || !out)
        return E_POINTER;
    *count = 0;
    *out = CoTaskMemAlloc(o->inspectable_count * sizeof(IID));
    if (!*out)
        return E_OUTOFMEMORY;
    for (unsigned i = 0; i < o->inspectable_count; ++i)
        (*out)[i] = *o->bindings[i].iid;
    *count = o->inspectable_count;
    return S_OK;
}
static HRESULT publish(Object *o, REFIID iid, void **out) {
    HRESULT hr = query(o, iid, out);
    drop(o);
    return hr;
}
#define UNKNOWN_METHODS(T, p)                                                                                          \
    static HRESULT WINAPI p##_query(T *s, REFIID id, void **v) { return query(owner(s), id, v); }                      \
    static ULONG WINAPI p##_add(T *s) { return retain(owner(s)); }                                                     \
    static ULONG WINAPI p##_release(T *s) { return drop(owner(s)); }
#define INSPECT_METHODS(T, p)                                                                                          \
    UNKNOWN_METHODS(T, p)                                                                                              \
    static HRESULT WINAPI p##_iids(T *s, ULONG *n, IID **v) { return object_iids(owner(s), n, v); }                    \
    static HRESULT WINAPI p##_name(T *s, HSTRING *v) {                                                                 \
        const WCHAR *n = owner(s)->name;                                                                               \
        return v ? WindowsCreateString(n, (UINT32)lstrlenW(n), v) : E_POINTER;                                         \
    }                                                                                                                  \
    static HRESULT WINAPI p##_trust(T *s, TrustLevel *v) {                                                             \
        (void)s;                                                                                                       \
        if (!v)                                                                                                        \
            return E_POINTER;                                                                                          \
        *v = BaseTrust;                                                                                                \
        return S_OK;                                                                                                   \
    }
#define UNKNOWN_SLOTS(p) p##_query, p##_add, p##_release
#define INSPECT_SLOTS(p) UNKNOWN_SLOTS(p), p##_iids, p##_name, p##_trust

/* 非 agile 的客體介面一律在取得它的 COM context 使用及釋放。 */
typedef struct {
    volatile LONG refs;
    IUnknown *value;
    IContextCallback *context;
    ULONG_PTR token;
    DWORD thread;
    BOOL agile;
} ApartmentRef;
typedef HRESULT (*RefWork)(IUnknown *, void *);
typedef struct {
    ApartmentRef *ref;
    RefWork work;
    void *arg;
} Dispatch;
static HRESULT WINAPI dispatch_ref(ComCallData *p) {
    Dispatch *d = p->pUserDefined;
    return d->work(d->ref->value, d->arg);
}
static HRESULT capture(IUnknown *value, ApartmentRef **out) {
    *out = NULL;
    ApartmentRef *r = alloc_zero(sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    IUnknown *agile = NULL;
    r->agile = SUCCEEDED(IUnknown_QueryInterface(value, &IID_IAgileObject, (void **)&agile));
    if (agile)
        IUnknown_Release(agile);
    if (!r->agile) {
        r->thread = GetCurrentThreadId();
        if (SUCCEEDED(CoGetContextToken(&r->token))) {
            HRESULT hr = CoGetObjectContext(&IID_IContextCallback, (void **)&r->context);
            if (FAILED(hr)) {
                dispose_memory(r);
                return hr;
            }
        }
    }
    r->refs = 1;
    r->value = value;
    IUnknown_AddRef(value);
    *out = r;
    return S_OK;
}
static BOOL local_ref(ApartmentRef *r) {
    ULONG_PTR token;
    return r->agile ||
           (r->token ? SUCCEEDED(CoGetContextToken(&token)) && token == r->token : GetCurrentThreadId() == r->thread);
}
static HRESULT with_ref(ApartmentRef *r, RefWork work, void *arg) {
    if (local_ref(r))
        return work(r->value, arg);
    if (!r->context)
        return RPC_E_WRONG_THREAD;
    Dispatch dispatch = {r, work, arg};
    ComCallData data = {0, 0, &dispatch};
    return IContextCallback_ContextCallback(r->context, dispatch_ref, &data, &IID_IContextCallback, 5, NULL);
}
static ApartmentRef *hold_ref(ApartmentRef *r) {
    if (r)
        InterlockedIncrement(&r->refs);
    return r;
}
static HRESULT release_here(IUnknown *u, void *arg) {
    (void)arg;
    IUnknown_Release(u);
    return S_OK;
}
static void release_ref(ApartmentRef *r) {
    if (!r || InterlockedDecrement(&r->refs))
        return;
    with_ref(r, release_here, NULL);
    if (r->context)
        IContextCallback_Release(r->context);
    dispose_memory(r);
}
typedef struct {
    REFIID id;
    IStream *marshaled;
} MarshalRequest;
static HRESULT marshal_here(IUnknown *u, void *data) {
    MarshalRequest *m = data;
    return CoMarshalInterThreadInterfaceInStream(m->id, u, &m->marshaled);
}
static HRESULT get_ref(ApartmentRef *r, REFIID id, void **out) {
    *out = NULL;
    if (!r)
        return S_OK;
    if (local_ref(r))
        return IUnknown_QueryInterface(r->value, id, out);
    MarshalRequest m = {id, NULL};
    HRESULT hr = with_ref(r, marshal_here, &m);
    return FAILED(hr) ? hr : CoGetInterfaceAndReleaseStream(m.marshaled, id, out);
}

typedef struct {
    Object object;
    UINT32 capacity;
    volatile LONG length;
    BYTE bytes[];
} StreamBuffer;
INSPECT_METHODS(IBuffer, buffer)
UNKNOWN_METHODS(IBufferByteAccess, access)
static HRESULT WINAPI buffer_capacity(IBuffer *s, UINT32 *v) {
    if (!v)
        return E_POINTER;
    *v = ((StreamBuffer *)owner(s))->capacity;
    return S_OK;
}
static HRESULT WINAPI buffer_length(IBuffer *s, UINT32 *v) {
    if (!v)
        return E_POINTER;
    *v = (UINT32)InterlockedCompareExchange(&((StreamBuffer *)owner(s))->length, 0, 0);
    return S_OK;
}
static HRESULT WINAPI buffer_resize(IBuffer *s, UINT32 v) {
    StreamBuffer *b = (StreamBuffer *)owner(s);
    if (v > b->capacity)
        return E_INVALIDARG;
    InterlockedExchange(&b->length, (LONG)v);
    return S_OK;
}
static HRESULT WINAPI buffer_bytes(IBufferByteAccess *s, BYTE **out) {
    if (!out)
        return E_POINTER;
    *out = ((StreamBuffer *)owner(s))->bytes;
    return S_OK;
}
static const IBufferVtbl buffer_vt = {INSPECT_SLOTS(buffer), buffer_capacity, buffer_length, buffer_resize};
static const IBufferByteAccessVtbl access_vt = {UNKNOWN_SLOTS(access), buffer_bytes};
static HRESULT make_buffer(UINT32 capacity, IBuffer **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    SIZE_T total = sizeof(StreamBuffer) + (SIZE_T)capacity;
    if (total < sizeof(StreamBuffer))
        return E_OUTOFMEMORY;
    StreamBuffer *b = alloc_zero(total);
    if (!b)
        return E_OUTOFMEMORY;
    static const Binding v[] = {{&stream_buffer, &buffer_vt}, {&stream_byte_access, &access_vt}};
    init_object(&b->object, v, 2, 1, L"Windows.Storage.Streams.Buffer", NULL);
    b->capacity = capacity;
    *out = (IBuffer *)&b->object.view[0];
    return S_OK;
}

#include "guest_winrt_stream_forward.inc"
#include "guest_winrt_stream_async.inc"
#include "guest_winrt_stream_reverse.inc"
#include "guest_winrt_stream_factory.inc"
