/* 系統 WinRT 類別常駐客體。
   Windows.Networking.Connectivity.NetworkInformation 與其 ConnectionProfile 家族沿用 IP Helper
   （GetAdaptersAddresses／GetIfEntry2／NotifyIpInterfaceChange）；Windows.Networking.HostName／EndpointPair
   沿用 Winsock 位址轉換；Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation
   沿用虛擬 SMBIOS（GetSystemFirmwareTable）與電腦名稱；密碼雜湊與 CryptographicBuffer 見 guest_winrt_system_crypto.inc，
   系統設定類、Package 與 ThreadPool 見 guest_winrt_system_settings.inc，語音合成見 guest_winrt_speech.inc，
   DispatcherQueue（含 coremessaging.dll 的 CreateDispatcherQueueController）見 guest_winrt_dispatcher_queue.inc，
   d3d11.dll 的 WinRT 裝置／表面包裝見 guest_winrt_direct3d.inc。ABI 依 Windows SDK 的 WinRT 介面。 */
#include "guest_winrt_system.h"
#include "guest_winrt_ftm.h"

static void *alloc_zero(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
static void dispose_memory(void *p) {
    if (p)
        HeapFree(GetProcessHeap(), 0, p);
}
static BOOL equal_iid(REFIID a, const GUID *b) { return a && b && !__builtin_memcmp(a, b, sizeof(GUID)); }
static void copy_bytes(void *to, const void *from, SIZE_T size) {
    for (SIZE_T i = 0; i < size; ++i)
        ((BYTE *)to)[i] = ((const BYTE *)from)[i];
}
static volatile LONG objects;

/* ---- IID ---- */
static const GUID iid_inspectable = {0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}};
static const GUID iid_agile = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
static const GUID iid_async_info = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID iid_activation = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID iid_statics = {0x5074f851, 0x950d, 0x4165, {0x9c, 0x15, 0x36, 0x56, 0x19, 0x48, 0x1e, 0xea}};
static const GUID iid_profile = {0x71ba143c, 0x598e, 0x49d0, {0x84, 0xeb, 0x8f, 0xeb, 0xae, 0xdc, 0xc1, 0x95}};
static const GUID iid_profile2 = {0xe2045145, 0x4c9f, 0x400c, {0x91, 0x50, 0x7e, 0xc7, 0xd6, 0xe2, 0x88, 0x8a}};
static const GUID iid_cost = {0xbad7d829, 0x3416, 0x4b10, {0xa2, 0x02, 0xba, 0xc0, 0xb0, 0x75, 0xbd, 0xae}};
static const GUID iid_cost2 = {0x8e113a05, 0xe209, 0x4549, {0xbb, 0x25, 0x5e, 0x0d, 0xb6, 0x91, 0xcb, 0x05}};
static const GUID iid_plan = {0x977a8b8c, 0x3885, 0x40f3, {0x88, 0x51, 0x42, 0xcd, 0x2b, 0xd5, 0x68, 0xbb}};
static const GUID iid_adapter = {0x3b542e03, 0x5388, 0x496c, {0xa8, 0xa3, 0xaf, 0xfd, 0x39, 0xae, 0xc2, 0xe6}};
static const GUID iid_item = {0x01bc4d39, 0xf5e0, 0x4567, {0xa2, 0x8c, 0x42, 0x08, 0x0c, 0x83, 0x1b, 0x2b}};
static const GUID iid_security = {0x7ca07e8d, 0x917b, 0x4b5f, {0xb8, 0x4d, 0x28, 0xf7, 0xa5, 0xac, 0x54, 0x02}};
static const GUID iid_usage = {0xc1431dd3, 0xb146, 0x4d39, {0xb9, 0x59, 0x0c, 0x69, 0xb0, 0x96, 0xc5, 0x12}};
static const GUID iid_wlan = {0x562098cb, 0xb35a, 0x4bf1, {0xa8, 0x84, 0xb7, 0x55, 0x7e, 0x88, 0xff, 0x86}};
static const GUID iid_proxy = {0xef3a60b4, 0x9004, 0x4dd6, {0xb7, 0xd8, 0xb3, 0xe5, 0x02, 0xf4, 0xaa, 0xd0}};
static const GUID iid_ip = {0xd85145e0, 0x138f, 0x47d7, {0x9b, 0x3a, 0x36, 0xbb, 0x48, 0x8c, 0xef, 0x33}};
static const GUID iid_host = {0xbf8ecaad, 0xed96, 0x49a7, {0x90, 0x84, 0xd4, 0x16, 0xca, 0xe8, 0x8d, 0xcb}};
static const GUID iid_host_factory = {0x458c23ed, 0x712f, 0x4576, {0xad, 0xf1, 0xc2, 0x0b, 0x2c, 0x64, 0x35, 0x58}};
static const GUID iid_host_statics = {0xf68cd4bf, 0xa388, 0x4e8b, {0x91, 0xea, 0x54, 0xdd, 0x6d, 0xd9, 0x01, 0xc0}};
static const GUID iid_pair = {0x33a0aa36, 0xf8fa, 0x4b30, {0xb8, 0x56, 0x76, 0x51, 0x7c, 0x3b, 0xd0, 0x6d}};
static const GUID iid_pair_factory = {0xb609d971, 0x64e0, 0x442b, {0xaa, 0x6f, 0xcc, 0x8c, 0x8f, 0x18, 0x1f, 0x78}};
static const GUID iid_eas = {0x54dfd981, 0x1968, 0x4ca3, {0xb9, 0x58, 0xe5, 0x95, 0xd1, 0x65, 0x05, 0xeb}};
static const GUID iid_eas2 = {0xffb35923, 0xbb26, 0x4d6a, {0x81, 0xbc, 0x16, 0x5a, 0xee, 0x0a, 0xd7, 0x54}};
static const GUID iid_reference_byte = {0xe5198cc8, 0x2873, 0x55f5, {0xb0, 0xa1, 0x84, 0xff, 0x9e, 0x4a, 0xad, 0x62}};
static const GUID iid_uri_factory = {0x44a9796f, 0x723e, 0x4fdf, {0xa2, 0x18, 0x03, 0x3e, 0x75, 0xb0, 0xc0, 0x84}};

/* ---- 物件模型：每個介面一個 view，QueryInterface 依 binding 表。所有物件皆為 agile（FTM）。 ---- */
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
    View view[3];
    volatile LONG refs;
    const Binding *bindings;
    unsigned count;
    const WCHAR *name;
    void (*destroy)(Object *);
    IUnknown *marshal;
};
static Object *owner(const void *view) { return ((const View *)view)->owner; }
static void *make_object(SIZE_T size, const Binding *bindings, unsigned count, const WCHAR *name,
                         void (*destroy)(Object *)) {
    Object *o = alloc_zero(size);
    if (!o)
        return NULL;
    o->refs = 1;
    o->bindings = bindings;
    o->count = count;
    o->name = name;
    o->destroy = destroy;
    o->marshal = (IUnknown *)(uintptr_t)-1;
    for (unsigned i = 0; i < count; ++i)
        o->view[i] = (View){bindings[i].vtable, o};
    InterlockedIncrement(&objects);
    return o;
}
static void rebind(Object *o, const Binding *bindings, unsigned count) {
    o->bindings = bindings;
    o->count = count;
    for (unsigned i = 0; i < count; ++i)
        o->view[i] = (View){bindings[i].vtable, o};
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
    if (equal_iid(iid, &IID_IUnknown) || equal_iid(iid, &iid_inspectable) || equal_iid(iid, &iid_agile))
        *out = &o->view[0];
    else if (equal_iid(iid, &IID_IMarshal))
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
    *out = CoTaskMemAlloc(o->count * sizeof(IID));
    if (!*out)
        return E_OUTOFMEMORY;
    for (unsigned i = 0; i < o->count; ++i)
        (*out)[i] = *o->bindings[i].iid;
    *count = o->count;
    return S_OK;
}
static HRESULT make_string(const WCHAR *text, HSTRING *out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    return text ? WindowsCreateString(text, (UINT32)lstrlenW(text), out) : S_OK;
}
/* 物件交給呼叫端：取得指定 view 後釋放建構時的引用。 */
static HRESULT publish(Object *o, const GUID *iid, void **out) {
    HRESULT hr = query(o, iid, out);
    drop(o);
    return hr;
}
#define UNKNOWN_METHODS(T, p)                                                                                          \
    static HRESULT STDMETHODCALLTYPE p##_query(T *s, REFIID id, void **v) { return query(owner(s), id, v); }           \
    static ULONG STDMETHODCALLTYPE p##_add(T *s) { return retain(owner(s)); }                                          \
    static ULONG STDMETHODCALLTYPE p##_release(T *s) { return drop(owner(s)); }
#define INSPECT_METHODS(T, p)                                                                                          \
    UNKNOWN_METHODS(T, p)                                                                                              \
    static HRESULT STDMETHODCALLTYPE p##_iids(T *s, ULONG *n, IID **v) { return object_iids(owner(s), n, v); }         \
    static HRESULT STDMETHODCALLTYPE p##_name(T *s, HSTRING *v) { return make_string(owner(s)->name, v); }             \
    static HRESULT STDMETHODCALLTYPE p##_trust(T *s, TrustLevel *v) {                                                  \
        (void)s;                                                                                                       \
        if (!v)                                                                                                        \
            return E_POINTER;                                                                                          \
        *v = BaseTrust;                                                                                                \
        return S_OK;                                                                                                   \
    }
#define INSPECT_SLOTS(p) p##_query, p##_add, p##_release, p##_iids, p##_name, p##_trust
#define CHECK_OUT(v)                                                                                                   \
    do {                                                                                                               \
        if (!(v))                                                                                                      \
            return E_POINTER;                                                                                          \
    } while (0)

/* ---- 集合：IVectorView<T>／IIterable<T>／IIterator<T>，元素為物件或 HSTRING ---- */
typedef struct {
    const GUID *view, *iterable, *iterator;
    const WCHAR *view_name, *iterator_name;
    BOOL strings;
} VectorType;
typedef struct {
    Object base;
    Binding binding[2];
    const VectorType *type;
    UINT32 size;
    void **items;
} Vector;
typedef struct {
    Object base;
    Binding binding[1];
    Vector *vector;
    UINT32 at;
} Iterator;
static void release_item(BOOL strings, void *item) {
    if (!item)
        return;
    if (strings)
        WindowsDeleteString((HSTRING)item);
    else
        IUnknown_Release((IUnknown *)item);
}
static HRESULT copy_item(BOOL strings, void *item, void **out) {
    *out = NULL;
    if (strings)
        return WindowsDuplicateString((HSTRING)item, (HSTRING *)out);
    if (item)
        IUnknown_AddRef((IUnknown *)item);
    *out = item;
    return S_OK;
}
static void destroy_vector(Object *o) {
    Vector *v = (Vector *)o;
    for (UINT32 i = 0; i < v->size; ++i)
        release_item(v->type->strings, v->items[i]);
    dispose_memory(v->items);
}
static void destroy_iterator(Object *o) { drop(&((Iterator *)o)->vector->base); }
static HRESULT STDMETHODCALLTYPE generic_query(void *s, REFIID id, void **v) { return query(owner(s), id, v); }
static ULONG STDMETHODCALLTYPE generic_add(void *s) { return retain(owner(s)); }
static ULONG STDMETHODCALLTYPE generic_release(void *s) { return drop(owner(s)); }
static HRESULT STDMETHODCALLTYPE generic_iids(void *s, ULONG *n, IID **v) { return object_iids(owner(s), n, v); }
static HRESULT STDMETHODCALLTYPE generic_name(void *s, HSTRING *v) { return make_string(owner(s)->name, v); }
static HRESULT STDMETHODCALLTYPE generic_trust(void *s, TrustLevel *v) {
    (void)s;
    CHECK_OUT(v);
    *v = BaseTrust;
    return S_OK;
}
#define GENERIC_SLOTS generic_query, generic_add, generic_release, generic_iids, generic_name, generic_trust
static HRESULT STDMETHODCALLTYPE vector_get_at(void *s, UINT32 index, void **out) {
    Vector *v = (Vector *)owner(s);
    CHECK_OUT(out);
    *out = NULL;
    if (index >= v->size)
        return E_BOUNDS;
    return copy_item(v->type->strings, v->items[index], out);
}
static HRESULT STDMETHODCALLTYPE vector_size(void *s, UINT32 *out) {
    CHECK_OUT(out);
    *out = ((Vector *)owner(s))->size;
    return S_OK;
}
static BOOL same_identity(void *a, void *b) {
    if (a == b)
        return TRUE;
    if (!a || !b)
        return FALSE;
    IUnknown *x = NULL, *y = NULL;
    BOOL same = SUCCEEDED(IUnknown_QueryInterface((IUnknown *)a, &IID_IUnknown, (void **)&x)) &&
                SUCCEEDED(IUnknown_QueryInterface((IUnknown *)b, &IID_IUnknown, (void **)&y)) && x == y;
    if (x)
        IUnknown_Release(x);
    if (y)
        IUnknown_Release(y);
    return same;
}
static HRESULT STDMETHODCALLTYPE vector_index_of(void *s, void *value, UINT32 *index, boolean *found) {
    Vector *v = (Vector *)owner(s);
    CHECK_OUT(index);
    CHECK_OUT(found);
    *index = 0;
    *found = FALSE;
    for (UINT32 i = 0; i < v->size; ++i) {
        INT32 order = 1;
        BOOL match = v->type->strings ? SUCCEEDED(WindowsCompareStringOrdinal((HSTRING)v->items[i], (HSTRING)value, &order)) && !order
                                      : same_identity(v->items[i], value);
        if (match) {
            *index = i;
            *found = TRUE;
            break;
        }
    }
    return S_OK;
}
static HRESULT copy_many(Vector *v, UINT32 start, UINT32 capacity, void **items, UINT32 *actual) {
    CHECK_OUT(actual);
    *actual = 0;
    if (start > v->size)
        return E_BOUNDS;
    if (capacity && !items)
        return E_POINTER;
    UINT32 n = v->size - start < capacity ? v->size - start : capacity;
    for (UINT32 i = 0; i < n; ++i) {
        HRESULT hr = copy_item(v->type->strings, v->items[start + i], &items[i]);
        if (FAILED(hr)) {
            while (i)
                release_item(v->type->strings, items[--i]);
            return hr;
        }
    }
    *actual = n;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE vector_get_many(void *s, UINT32 start, UINT32 capacity, void **items, UINT32 *actual) {
    return copy_many((Vector *)owner(s), start, capacity, items, actual);
}
static const IteratorVtbl iterator_vt;
static HRESULT STDMETHODCALLTYPE vector_first(void *s, void **out) {
    Vector *v = (Vector *)owner(s);
    CHECK_OUT(out);
    *out = NULL;
    Iterator *it = make_object(sizeof(Iterator), NULL, 0, v->type->iterator_name, destroy_iterator);
    if (!it)
        return E_OUTOFMEMORY;
    it->binding[0] = (Binding){v->type->iterator, &iterator_vt};
    rebind(&it->base, it->binding, 1);
    retain(&v->base);
    it->vector = v;
    return publish(&it->base, v->type->iterator, out);
}
static HRESULT STDMETHODCALLTYPE iterator_current(void *s, void **out) {
    Iterator *it = (Iterator *)owner(s);
    CHECK_OUT(out);
    *out = NULL;
    if (it->at >= it->vector->size)
        return E_BOUNDS;
    return copy_item(it->vector->type->strings, it->vector->items[it->at], out);
}
static HRESULT STDMETHODCALLTYPE iterator_has(void *s, boolean *out) {
    Iterator *it = (Iterator *)owner(s);
    CHECK_OUT(out);
    *out = it->at < it->vector->size;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE iterator_next(void *s, boolean *out) {
    Iterator *it = (Iterator *)owner(s);
    CHECK_OUT(out);
    if (it->at < it->vector->size)
        ++it->at;
    *out = it->at < it->vector->size;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE iterator_many(void *s, UINT32 capacity, void **items, UINT32 *actual) {
    Iterator *it = (Iterator *)owner(s);
    HRESULT hr = copy_many(it->vector, it->at, capacity, items, actual);
    if (SUCCEEDED(hr))
        it->at += *actual;
    return hr;
}
static const VectorViewVtbl vector_vt = {GENERIC_SLOTS, vector_get_at, vector_size, vector_index_of, vector_get_many};
static const IterableVtbl iterable_vt = {GENERIC_SLOTS, vector_first};
static const IteratorVtbl iterator_vt = {GENERIC_SLOTS, iterator_current, iterator_has, iterator_next, iterator_many};

static const GUID vv_profile = {0x6db1b492, 0x3852, 0x5df8, {0xa2, 0x9d, 0x69, 0x44, 0x00, 0x2f, 0x58, 0xd4}};
static const GUID it_profile = {0x34dabef9, 0x87d0, 0x5b1c, {0xa7, 0xac, 0x9d, 0x29, 0x0a, 0xde, 0xb0, 0xc8}};
static const GUID ir_profile = {0x89913732, 0xa08b, 0x5cb2, {0xaf, 0x16, 0xbb, 0xbb, 0x22, 0x23, 0x83, 0x9e}};
static const GUID vv_lan = {0x41286159, 0xb91d, 0x5736, {0xad, 0x8b, 0xe1, 0x6f, 0xcf, 0x8a, 0xce, 0xd0}};
static const GUID it_lan = {0xaccef3cd, 0x5d92, 0x5c01, {0x8a, 0xc4, 0x79, 0xfe, 0x74, 0xcd, 0x73, 0x3e}};
static const GUID ir_lan = {0x2c5d2f7e, 0xce9c, 0x5253, {0xa0, 0xf4, 0x01, 0xe5, 0xbd, 0xc1, 0x19, 0x88}};
static const GUID vv_host = {0xf4706ab1, 0x55a3, 0x5270, {0xaf, 0xb2, 0x73, 0x29, 0x88, 0xfe, 0x82, 0x27}};
static const GUID it_host = {0x9e5f3ed0, 0xcf1c, 0x5d38, {0x83, 0x2c, 0xac, 0xea, 0x61, 0x64, 0xbf, 0x5c}};
static const GUID ir_host = {0x557bf83c, 0xa428, 0x5dbd, {0xa0, 0xfe, 0x05, 0xf6, 0xee, 0x54, 0x3d, 0x45}};
static const GUID vv_pair = {0x8780a851, 0x6d48, 0x5006, {0x92, 0x88, 0x81, 0xf3, 0xd7, 0x04, 0x5a, 0x96}};
static const GUID it_pair = {0xd7ec83c4, 0xa17b, 0x51bf, {0x89, 0x97, 0xaa, 0x33, 0xb9, 0x10, 0x2d, 0xc9}};
static const GUID ir_pair = {0xc899ff9f, 0xe6f5, 0x5673, {0x81, 0x0c, 0x04, 0xe2, 0xff, 0x98, 0x70, 0x4f}};
static const GUID vv_string = {0x2f13c006, 0xa03a, 0x5f69, {0xb0, 0x90, 0x75, 0xa4, 0x3e, 0x33, 0x42, 0x3e}};
static const GUID it_string = {0xe2fcc7c1, 0x3bfc, 0x5a0b, {0xb2, 0xb0, 0x72, 0xe7, 0x69, 0xd1, 0xcb, 0x7e}};
static const GUID ir_string = {0x8c304ebb, 0x6615, 0x50a4, {0x88, 0x29, 0x87, 0x9e, 0xcd, 0x44, 0x32, 0x36}};
static const GUID vv_uri = {0x4b8385bd, 0xa2cd, 0x5ff1, {0xbf, 0x74, 0x7e, 0xa5, 0x80, 0x42, 0x3e, 0x50}};
static const GUID it_uri = {0xb0d63b78, 0x78ad, 0x5e31, {0xb6, 0xd8, 0xe3, 0x2a, 0x0e, 0x16, 0xc4, 0x47}};
static const GUID ir_uri = {0x1c157d0f, 0x5efe, 0x5cec, {0xbb, 0xd6, 0x0c, 0x6c, 0xe9, 0xaf, 0x07, 0xa5}};
static const GUID vv_usage = {0xb3853391, 0x40b6, 0x5cf5, {0x8f, 0x46, 0x48, 0x82, 0x69, 0x1d, 0x1f, 0xf7}};
static const GUID it_usage = {0xdd2656b1, 0x8360, 0x5772, {0xb2, 0x72, 0xc4, 0x7f, 0x7f, 0x0f, 0xc7, 0xa6}};
static const GUID ir_usage = {0x5fafb57b, 0x9c82, 0x50a1, {0x99, 0x70, 0x69, 0xf9, 0xcb, 0x06, 0x96, 0x95}};
static const GUID vv_interval = {0xa3d0d117, 0x9e21, 0x5919, {0xb7, 0xa0, 0xc8, 0x19, 0x0b, 0xd5, 0x5a, 0xc5}};
static const GUID it_interval = {0x58051a8b, 0xb259, 0x5414, {0x9b, 0x9a, 0xca, 0xa0, 0x78, 0x9e, 0x83, 0x3e}};
static const GUID ir_interval = {0x741cea48, 0x651c, 0x5fd9, {0x93, 0x1e, 0x4f, 0x91, 0xb5, 0x21, 0xe1, 0x82}};
#define VECTOR_NAME(t) L"Windows.Foundation.Collections.IVectorView`1<" t L">"
#define ITERATOR_NAME(t) L"Windows.Foundation.Collections.IIterator`1<" t L">"
#define VECTOR_TYPE(id, t, s) static const VectorType vt_##id = {&vv_##id, &it_##id, &ir_##id, VECTOR_NAME(t), ITERATOR_NAME(t), s};
VECTOR_TYPE(profile, L"Windows.Networking.Connectivity.ConnectionProfile", FALSE)
VECTOR_TYPE(lan, L"Windows.Networking.Connectivity.LanIdentifier", FALSE)
VECTOR_TYPE(host, L"Windows.Networking.HostName", FALSE)
VECTOR_TYPE(pair, L"Windows.Networking.EndpointPair", FALSE)
VECTOR_TYPE(string, L"String", TRUE)
VECTOR_TYPE(uri, L"Windows.Foundation.Uri", FALSE)
VECTOR_TYPE(usage, L"Windows.Networking.Connectivity.NetworkUsage", FALSE)
VECTOR_TYPE(interval, L"Windows.Networking.Connectivity.ConnectivityInterval", FALSE)

/* items 的引用移交給集合；失敗時由本函式釋放。 */
static HRESULT make_vector(const VectorType *type, void **items, UINT32 size, void **out) {
    *out = NULL;
    Vector *v = make_object(sizeof(Vector), NULL, 0, type->view_name, destroy_vector);
    if (!v) {
        for (UINT32 i = 0; i < size; ++i)
            release_item(type->strings, items[i]);
        dispose_memory(items);
        return E_OUTOFMEMORY;
    }
    v->binding[0] = (Binding){type->view, &vector_vt};
    v->binding[1] = (Binding){type->iterable, &iterable_vt};
    rebind(&v->base, v->binding, 2);
    v->type = type;
    v->items = items;
    v->size = size;
    return publish(&v->base, type->view, out);
}

/* ---- 已完成的 IAsyncOperation<T>（IAsyncInfo 共用同一物件） ---- */
typedef struct {
    Object base;
    Binding binding[2];
    void *result;
    IUnknown *handler;
    volatile LONG assigned, closed;
    UINT32 id;
} Async;
static volatile LONG async_ids;
static void destroy_async(Object *o) {
    Async *a = (Async *)o;
    if (a->result)
        IUnknown_Release((IUnknown *)a->result);
    if (a->handler)
        IUnknown_Release(a->handler);
}
static HRESULT STDMETHODCALLTYPE async_put_completed(void *s, IUnknown *handler) {
    Async *a = (Async *)owner(s);
    if (a->closed)
        return E_ILLEGAL_METHOD_CALL;
    if (!handler)
        return E_INVALIDARG;
    if (InterlockedExchange(&a->assigned, 1))
        return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    IUnknown_AddRef(handler);
    a->handler = handler;
    /* 作業在建立時已完成：指定處理常式後立即以 Completed 通知。 */
    return ((const AsyncHandlerVtbl *)*(void **)handler)->Invoke(handler, s, Completed);
}
static HRESULT STDMETHODCALLTYPE async_get_completed(void *s, IUnknown **out) {
    Async *a = (Async *)owner(s);
    CHECK_OUT(out);
    *out = a->handler;
    if (a->handler)
        IUnknown_AddRef(a->handler);
    return a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}
static HRESULT STDMETHODCALLTYPE async_results(void *s, void **out) {
    Async *a = (Async *)owner(s);
    CHECK_OUT(out);
    *out = NULL;
    if (a->closed)
        return E_ILLEGAL_METHOD_CALL;
    if (a->result)
        IUnknown_AddRef((IUnknown *)a->result);
    *out = a->result;
    return S_OK;
}
INSPECT_METHODS(IAsyncInfo, info)
static HRESULT STDMETHODCALLTYPE info_id(IAsyncInfo *s, UINT32 *out) {
    CHECK_OUT(out);
    *out = ((Async *)owner(s))->id;
    return ((Async *)owner(s))->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}
static HRESULT STDMETHODCALLTYPE info_status(IAsyncInfo *s, AsyncStatus *out) {
    CHECK_OUT(out);
    *out = Completed;
    return ((Async *)owner(s))->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}
static HRESULT STDMETHODCALLTYPE info_error(IAsyncInfo *s, HRESULT *out) {
    CHECK_OUT(out);
    *out = S_OK;
    return ((Async *)owner(s))->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}
static HRESULT STDMETHODCALLTYPE info_cancel(IAsyncInfo *s) {
    return ((Async *)owner(s))->closed ? E_ILLEGAL_METHOD_CALL : S_OK; /* 已完成的作業取消無效果。 */
}
static HRESULT STDMETHODCALLTYPE info_close(IAsyncInfo *s) {
    InterlockedExchange(&((Async *)owner(s))->closed, 1);
    return S_OK;
}
static const AsyncOperationVtbl async_vt = {GENERIC_SLOTS, async_put_completed, async_get_completed, async_results};
static const IAsyncInfoVtbl info_vt = {INSPECT_SLOTS(info), info_id, info_status, info_error, info_cancel, info_close};
static const GUID ao_proxy = {0x1e7651f6, 0x6562, 0x59c7, {0x9a, 0xf3, 0x87, 0x56, 0x63, 0x6e, 0xee, 0xe2}};
static const GUID ao_profile = {0x5bf519ca, 0x8adb, 0x5ab5, {0xab, 0xb8, 0xff, 0x1b, 0xbe, 0x5d, 0x2d, 0xe8}};
static const GUID ao_usage = {0x05c9e081, 0x6229, 0x5049, {0x8e, 0xea, 0xa4, 0x98, 0x40, 0x7c, 0x00, 0xd5}};
static const GUID ao_interval = {0xaf96d70b, 0x41c7, 0x5dc6, {0x98, 0x95, 0xea, 0x04, 0x3a, 0x88, 0x5d, 0x8d}};
/* result 的引用移交給作業。 */
static HRESULT make_async(const GUID *iid, const WCHAR *name, IUnknown *result, void **out) {
    *out = NULL;
    Async *a = make_object(sizeof(Async), NULL, 0, name, destroy_async);
    if (!a) {
        if (result)
            IUnknown_Release(result);
        return E_OUTOFMEMORY;
    }
    a->binding[0] = (Binding){iid, &async_vt};
    a->binding[1] = (Binding){&iid_async_info, &info_vt};
    rebind(&a->base, a->binding, 2);
    a->result = result;
    a->id = (UINT32)InterlockedIncrement(&async_ids);
    return publish(&a->base, iid, out);
}

/* ---- 網路介面快照 ---- */
typedef struct {
    WCHAR name[257];
    NetworkConnectivityLevel level;
    UINT32 iana, metric;
    GUID adapter_id, network_id;
    UINT64 transmit, receive;
    NET_LUID luid;
} NetInfo;
static GUID derive_guid(const void *data, SIZE_T size, UINT64 salt) {
    UINT64 a = 0xcbf29ce484222325ULL ^ salt, b = 0x6c62272e07bb0142ULL + salt;
    for (SIZE_T i = 0; i < size; ++i) {
        a = (a ^ ((const BYTE *)data)[i]) * 0x100000001b3ULL;
        b = (b ^ ((const BYTE *)data)[i] ^ (a >> 32)) * 0x100000001b3ULL;
    }
    GUID g;
    copy_bytes(&g, &a, 8);
    copy_bytes((BYTE *)&g + 8, &b, 8);
    g.Data3 = (USHORT)((g.Data3 & 0x0fff) | 0x5000);
    g.Data4[0] = (BYTE)((g.Data4[0] & 0x3f) | 0x80);
    return g;
}
static BOOL adapter_guid(const char *name, GUID *out) {
    WCHAR text[64];
    unsigned n = 0;
    while (name && name[n] && n + 1 < ARRAYSIZE(text)) {
        text[n] = (WCHAR)(unsigned char)name[n];
        ++n;
    }
    text[n] = 0;
    return n == 38 && SUCCEEDED(IIDFromString(text, out));
}
static IP_ADAPTER_ADDRESSES *adapter_list(void) {
    ULONG size = 16384;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        IP_ADAPTER_ADDRESSES *list = alloc_zero(size);
        if (!list)
            return NULL;
        ULONG result = GetAdaptersAddresses(AF_UNSPEC,
                                            GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                                GAA_FLAG_SKIP_DNS_SERVER,
                                            NULL, list, &size);
        if (result == NO_ERROR)
            return list;
        dispose_memory(list);
        if (result != ERROR_BUFFER_OVERFLOW)
            return NULL;
    }
    return NULL;
}
static BOOL usable_adapter(const IP_ADAPTER_ADDRESSES *a) {
    return a->OperStatus == IfOperStatusUp && a->IfType != IF_TYPE_SOFTWARE_LOOPBACK && a->IfType != IF_TYPE_TUNNEL &&
           a->FirstUnicastAddress;
}
static void describe(const IP_ADAPTER_ADDRESSES *a, NetInfo *info) {
    *info = (NetInfo){0};
    lstrcpynW(info->name, a->FriendlyName ? a->FriendlyName : L"", ARRAYSIZE(info->name));
    info->level = a->FirstGatewayAddress ? NetworkConnectivityLevel_InternetAccess : NetworkConnectivityLevel_LocalAccess;
    info->iana = a->IfType;
    info->metric = a->Ipv4Metric ? a->Ipv4Metric : a->Ipv6Metric;
    info->transmit = a->TransmitLinkSpeed;
    info->receive = a->ReceiveLinkSpeed;
    info->luid = a->Luid;
    if (!adapter_guid(a->AdapterName, &info->adapter_id))
        info->adapter_id = derive_guid(&a->Luid, sizeof(a->Luid), 1);
    /* NLA 的網路識別依所連網路決定：以介面卡與預設閘道位址導出穩定識別。 */
    BYTE seed[16 + 28] = {0};
    copy_bytes(seed, &info->adapter_id, 16);
    if (a->FirstGatewayAddress && a->FirstGatewayAddress->Address.lpSockaddr) {
        int length = a->FirstGatewayAddress->Address.iSockaddrLength;
        copy_bytes(seed + 16, a->FirstGatewayAddress->Address.lpSockaddr, length > 28 ? 28 : (SIZE_T)(length < 0 ? 0 : length));
    }
    info->network_id = derive_guid(seed, sizeof(seed), 2);
}
static HRESULT collect_networks(NetInfo **out, UINT32 *count) {
    *out = NULL;
    *count = 0;
    IP_ADAPTER_ADDRESSES *list = adapter_list();
    if (!list)
        return S_OK; /* 沒有可用介面卡時視為無連線。 */
    UINT32 n = 0;
    for (IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next)
        n += usable_adapter(a);
    NetInfo *infos = n ? alloc_zero(n * sizeof(NetInfo)) : NULL;
    if (n && !infos) {
        dispose_memory(list);
        return E_OUTOFMEMORY;
    }
    UINT32 i = 0;
    for (IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next)
        if (usable_adapter(a))
            describe(a, &infos[i++]);
    dispose_memory(list);
    *out = infos;
    *count = n;
    return S_OK;
}
static int internet_index(const NetInfo *infos, UINT32 count) {
    int best = -1;
    for (UINT32 i = 0; i < count; ++i)
        if (infos[i].level == NetworkConnectivityLevel_InternetAccess && (best < 0 || infos[i].metric < infos[best].metric))
            best = (int)i;
    return best;
}

/* ---- ConnectionProfile 家族 ---- */
typedef struct {
    Object base;
    NetInfo info;
} NetObject;
static HRESULT make_profile(const NetInfo *info, void **out);
INSPECT_METHODS(IConnectionCost, cost)
INSPECT_METHODS(IConnectionCost2, cost2)
static HRESULT STDMETHODCALLTYPE cost_type(IConnectionCost *s, NetworkCostType *out) {
    CHECK_OUT(out);
    const UINT32 iana = ((NetObject *)owner(s))->info.iana;
    *out = iana == 243 || iana == 244 ? NetworkCostType_Unknown : NetworkCostType_Unrestricted;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE cost_false(IConnectionCost *s, boolean *out) {
    (void)s;
    CHECK_OUT(out);
    *out = FALSE;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE cost2_background(IConnectionCost2 *s, boolean *out) {
    (void)s;
    CHECK_OUT(out);
    *out = FALSE;
    return S_OK;
}
static const IConnectionCostVtbl cost_vt = {INSPECT_SLOTS(cost), cost_type, cost_false, cost_false, cost_false};
static const IConnectionCost2Vtbl cost2_vt = {INSPECT_SLOTS(cost2), cost2_background};
static const Binding cost_bindings[] = {{&iid_cost, &cost_vt}, {&iid_cost2, &cost2_vt}};

INSPECT_METHODS(IDataPlanStatus, plan)
/* 非行動數據連線沒有資料方案：所有欄位都是 null reference。 */
static HRESULT STDMETHODCALLTYPE plan_null(IDataPlanStatus *s, void **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    return S_OK;
}
static const IDataPlanStatusVtbl plan_vt = {INSPECT_SLOTS(plan),
                                            (void *)plan_null,
                                            (void *)plan_null,
                                            (void *)plan_null,
                                            (void *)plan_null,
                                            (void *)plan_null,
                                            (void *)plan_null};
static const Binding plan_bindings[] = {{&iid_plan, &plan_vt}};

INSPECT_METHODS(INetworkItem, item)
static HRESULT STDMETHODCALLTYPE item_id(INetworkItem *s, GUID *out) {
    CHECK_OUT(out);
    *out = ((NetObject *)owner(s))->info.network_id;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE item_types(INetworkItem *s, NetworkTypes *out) {
    CHECK_OUT(out);
    *out = ((NetObject *)owner(s))->info.level == NetworkConnectivityLevel_InternetAccess
               ? (NetworkTypes)(NetworkTypes_Internet | NetworkTypes_PrivateNetwork)
               : NetworkTypes_PrivateNetwork;
    return S_OK;
}
static const INetworkItemVtbl item_vt = {INSPECT_SLOTS(item), item_id, item_types};
static const Binding item_bindings[] = {{&iid_item, &item_vt}};

static HRESULT make_net_object(const NetInfo *info, const Binding *bindings, unsigned count, const WCHAR *name,
                               const GUID *iid, void **out) {
    *out = NULL;
    NetObject *o = make_object(sizeof(NetObject), bindings, count, name, NULL);
    if (!o)
        return E_OUTOFMEMORY;
    o->info = *info;
    return publish(&o->base, iid, out);
}

INSPECT_METHODS(INetworkAdapter, adapter)
static HRESULT STDMETHODCALLTYPE adapter_out(INetworkAdapter *s, UINT64 *out) {
    CHECK_OUT(out);
    *out = ((NetObject *)owner(s))->info.transmit;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE adapter_in(INetworkAdapter *s, UINT64 *out) {
    CHECK_OUT(out);
    *out = ((NetObject *)owner(s))->info.receive;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE adapter_iana(INetworkAdapter *s, UINT32 *out) {
    CHECK_OUT(out);
    *out = ((NetObject *)owner(s))->info.iana;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE adapter_item(INetworkAdapter *s, INetworkItem **out) {
    CHECK_OUT(out);
    return make_net_object(&((NetObject *)owner(s))->info, item_bindings, 1, L"Windows.Networking.Connectivity.NetworkItem",
                           &iid_item, (void **)out);
}
static HRESULT STDMETHODCALLTYPE adapter_id(INetworkAdapter *s, GUID *out) {
    CHECK_OUT(out);
    *out = ((NetObject *)owner(s))->info.adapter_id;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE adapter_profile(INetworkAdapter *s, void **out) {
    CHECK_OUT(out);
    *out = NULL;
    /* 依目前狀態尋找此介面卡的連線設定檔；已中斷時結果為 null。 */
    NetInfo *infos = NULL;
    UINT32 count = 0;
    HRESULT hr = collect_networks(&infos, &count);
    if (FAILED(hr))
        return hr;
    IUnknown *profile = NULL;
    for (UINT32 i = 0; i < count; ++i)
        if (equal_iid(&infos[i].adapter_id, &((NetObject *)owner(s))->info.adapter_id)) {
            hr = make_profile(&infos[i], (void **)&profile);
            break;
        }
    dispose_memory(infos);
    if (FAILED(hr))
        return hr;
    return make_async(&ao_profile, L"Windows.Foundation.IAsyncOperation`1<Windows.Networking.Connectivity.ConnectionProfile>",
                      profile, out);
}
static const INetworkAdapterVtbl adapter_vt = {INSPECT_SLOTS(adapter), adapter_out,   adapter_in,
                                               adapter_iana,           adapter_item,  adapter_id,
                                               (void *)adapter_profile};
static const Binding adapter_bindings[] = {{&iid_adapter, &adapter_vt}};
#define ADAPTER_NAME L"Windows.Networking.Connectivity.NetworkAdapter"

INSPECT_METHODS(INetworkSecuritySettings, security)
static HRESULT STDMETHODCALLTYPE security_auth(INetworkSecuritySettings *s, NetworkAuthenticationType *out) {
    CHECK_OUT(out);
    *out = ((NetObject *)owner(s))->info.iana == 71 ? NetworkAuthenticationType_Unknown : NetworkAuthenticationType_None;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE security_encryption(INetworkSecuritySettings *s, NetworkEncryptionType *out) {
    CHECK_OUT(out);
    *out = ((NetObject *)owner(s))->info.iana == 71 ? NetworkEncryptionType_Unknown : NetworkEncryptionType_None;
    return S_OK;
}
static const INetworkSecuritySettingsVtbl security_vt = {INSPECT_SLOTS(security), security_auth, security_encryption};
static const Binding security_bindings[] = {{&iid_security, &security_vt}};

typedef struct {
    Object base;
    UINT64 sent, received;
} Usage;
INSPECT_METHODS(IDataUsage, usage)
static HRESULT STDMETHODCALLTYPE usage_sent(IDataUsage *s, UINT64 *out) {
    CHECK_OUT(out);
    *out = ((Usage *)owner(s))->sent;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE usage_received(IDataUsage *s, UINT64 *out) {
    CHECK_OUT(out);
    *out = ((Usage *)owner(s))->received;
    return S_OK;
}
static const IDataUsageVtbl usage_vt = {INSPECT_SLOTS(usage), usage_sent, usage_received};
static const Binding usage_bindings[] = {{&iid_usage, &usage_vt}};

INSPECT_METHODS(IWlanConnectionProfileDetails, wlan)
static HRESULT STDMETHODCALLTYPE wlan_ssid(IWlanConnectionProfileDetails *s, HSTRING *out) {
    return make_string(((NetObject *)owner(s))->info.name, out);
}
static const IWlanConnectionProfileDetailsVtbl wlan_vt = {INSPECT_SLOTS(wlan), wlan_ssid};
static const Binding wlan_bindings[] = {{&iid_wlan, &wlan_vt}};

INSPECT_METHODS(IConnectionProfile, profile)
INSPECT_METHODS(IConnectionProfile2, profile2)
static const NetInfo *profile_info(void *view) { return &((NetObject *)owner(view))->info; }
static HRESULT STDMETHODCALLTYPE profile_name_get(IConnectionProfile *s, HSTRING *out) { return make_string(profile_info(s)->name, out); }
static HRESULT STDMETHODCALLTYPE profile_level(IConnectionProfile *s, NetworkConnectivityLevel *out) {
    CHECK_OUT(out);
    *out = profile_info(s)->level;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE profile_names(IConnectionProfile *s, __FIVectorView_1_HSTRING **out) {
    CHECK_OUT(out);
    void **items = alloc_zero(sizeof(void *));
    if (!items)
        return E_OUTOFMEMORY;
    HRESULT hr = make_string(profile_info(s)->name, (HSTRING *)&items[0]);
    if (FAILED(hr)) {
        dispose_memory(items);
        return hr;
    }
    return make_vector(&vt_string, items, 1, (void **)out);
}
static HRESULT STDMETHODCALLTYPE profile_cost(IConnectionProfile *s, IConnectionCost **out) {
    CHECK_OUT(out);
    return make_net_object(profile_info(s), cost_bindings, 2, L"Windows.Networking.Connectivity.ConnectionCost", &iid_cost, (void **)out);
}
static HRESULT STDMETHODCALLTYPE profile_plan(IConnectionProfile *s, IDataPlanStatus **out) {
    CHECK_OUT(out);
    return make_net_object(profile_info(s), plan_bindings, 1, L"Windows.Networking.Connectivity.DataPlanStatus", &iid_plan, (void **)out);
}
static HRESULT STDMETHODCALLTYPE profile_adapter(IConnectionProfile *s, INetworkAdapter **out) {
    CHECK_OUT(out);
    return make_net_object(profile_info(s), adapter_bindings, 1, ADAPTER_NAME, &iid_adapter, (void **)out);
}
static HRESULT local_usage(const NetInfo *info, DateTime start, DateTime end, IDataUsage **out) {
    CHECK_OUT(out);
    *out = NULL;
    if (end.UniversalTime < start.UniversalTime)
        return E_INVALIDARG;
    /* 介面計數器自開機累計；沒有逐時段紀錄，以累計量回答涵蓋目前時間的區間。 */
    MIB_IF_ROW2 row = {0};
    row.InterfaceLuid = info->luid;
    Usage *u = make_object(sizeof(Usage), usage_bindings, 1, L"Windows.Networking.Connectivity.DataUsage", NULL);
    if (!u)
        return E_OUTOFMEMORY;
    if (GetIfEntry2(&row) == NO_ERROR) {
        u->sent = row.OutOctets;
        u->received = row.InOctets;
    }
    return publish(&u->base, &iid_usage, (void **)out);
}
static HRESULT STDMETHODCALLTYPE profile_local_usage(IConnectionProfile *s, DateTime start, DateTime end, IDataUsage **out) {
    return local_usage(profile_info(s), start, end, out);
}
static HRESULT STDMETHODCALLTYPE profile_roaming_usage(IConnectionProfile *s, DateTime start, DateTime end, RoamingStates states,
                                                       IDataUsage **out) {
    /* 非行動數據介面永遠不在漫遊：只要求漫遊狀態時用量為零。 */
    if (states && !(states & RoamingStates_NotRoaming)) {
        CHECK_OUT(out);
        *out = NULL;
        Usage *u = make_object(sizeof(Usage), usage_bindings, 1, L"Windows.Networking.Connectivity.DataUsage", NULL);
        return u ? publish(&u->base, &iid_usage, (void **)out) : E_OUTOFMEMORY;
    }
    return local_usage(profile_info(s), start, end, out);
}
static HRESULT STDMETHODCALLTYPE profile_security(IConnectionProfile *s, INetworkSecuritySettings **out) {
    CHECK_OUT(out);
    return make_net_object(profile_info(s), security_bindings, 1, L"Windows.Networking.Connectivity.NetworkSecuritySettings",
                           &iid_security, (void **)out);
}
static HRESULT STDMETHODCALLTYPE profile2_wwan(IConnectionProfile2 *s, boolean *out) {
    CHECK_OUT(out);
    *out = profile_info(s)->iana == 243 || profile_info(s)->iana == 244;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE profile2_wlan(IConnectionProfile2 *s, boolean *out) {
    CHECK_OUT(out);
    *out = profile_info(s)->iana == 71;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE profile2_wwan_details(IConnectionProfile2 *s, IWwanConnectionProfileDetails **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL; /* 沒有行動數據介面。 */
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE profile2_wlan_details(IConnectionProfile2 *s, IWlanConnectionProfileDetails **out) {
    CHECK_OUT(out);
    *out = NULL;
    if (profile_info(s)->iana != 71)
        return S_OK;
    return make_net_object(profile_info(s), wlan_bindings, 1, L"Windows.Networking.Connectivity.WlanConnectionProfileDetails",
                           &iid_wlan, (void **)out);
}
static HRESULT STDMETHODCALLTYPE profile2_null(IConnectionProfile2 *s, void **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL; /* ServiceProviderGuid／SignalBars 只屬於行動數據與無線訊號資訊。 */
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE profile2_domain(IConnectionProfile2 *s, DomainConnectivityLevel *out) {
    (void)s;
    CHECK_OUT(out);
    *out = DomainConnectivityLevel_None;
    return S_OK;
}
static HRESULT empty_async(const VectorType *type, const GUID *iid, const WCHAR *name, void **out) {
    IUnknown *vector = NULL;
    HRESULT hr = make_vector(type, NULL, 0, (void **)&vector);
    return SUCCEEDED(hr) ? make_async(iid, name, vector, out) : hr;
}
static HRESULT STDMETHODCALLTYPE profile2_usage(IConnectionProfile2 *s, DateTime start, DateTime end,
                                                DataUsageGranularity granularity, NetworkUsageStates states, void **out) {
    (void)s;
    (void)granularity;
    (void)states;
    CHECK_OUT(out);
    *out = NULL;
    if (end.UniversalTime < start.UniversalTime)
        return E_INVALIDARG;
    /* 沒有逐時段的用量紀錄。 */
    return empty_async(&vt_usage, &ao_usage,
                       L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.Networking.Connectivity.NetworkUsage>>",
                       out);
}
static HRESULT STDMETHODCALLTYPE profile2_intervals(IConnectionProfile2 *s, DateTime start, DateTime end,
                                                    NetworkUsageStates states, void **out) {
    (void)s;
    (void)states;
    CHECK_OUT(out);
    *out = NULL;
    if (end.UniversalTime < start.UniversalTime)
        return E_INVALIDARG;
    return empty_async(&vt_interval, &ao_interval,
                       L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.Networking.Connectivity.ConnectivityInterval>>",
                       out);
}
static const IConnectionProfileVtbl profile_vt = {INSPECT_SLOTS(profile), profile_name_get,      profile_level,
                                                  profile_names,          profile_cost,          profile_plan,
                                                  profile_adapter,        profile_local_usage,   profile_roaming_usage,
                                                  profile_security};
static const IConnectionProfile2Vtbl profile2_vt = {INSPECT_SLOTS(profile2),
                                                    profile2_wwan,
                                                    profile2_wlan,
                                                    profile2_wwan_details,
                                                    profile2_wlan_details,
                                                    (void *)profile2_null,
                                                    (void *)profile2_null,
                                                    profile2_domain,
                                                    (void *)profile2_usage,
                                                    (void *)profile2_intervals};
static const Binding profile_bindings[] = {{&iid_profile, &profile_vt}, {&iid_profile2, &profile2_vt}};
static HRESULT make_profile(const NetInfo *info, void **out) {
    return make_net_object(info, profile_bindings, 2, L"Windows.Networking.Connectivity.ConnectionProfile", &iid_profile, out);
}

/* ---- HostName ---- */
typedef struct {
    Object base;
    HostNameType type;
    HSTRING raw, canonical;
    IUnknown *ip;
} Host;
static void destroy_host(Object *o) {
    Host *h = (Host *)o;
    WindowsDeleteString(h->raw);
    WindowsDeleteString(h->canonical);
    if (h->ip)
        IUnknown_Release(h->ip);
}
typedef struct {
    Object base;
    NetInfo info;
    BYTE prefix;
} IpInfo;
typedef struct {
    Object base;
    BYTE value;
} ByteRef;
static HRESULT STDMETHODCALLTYPE byte_value(void *s, BYTE *out) {
    CHECK_OUT(out);
    *out = ((ByteRef *)owner(s))->value;
    return S_OK;
}
static const ReferenceVtbl byte_vt = {GENERIC_SLOTS, byte_value};
static const Binding byte_bindings[] = {{&iid_reference_byte, &byte_vt}};
INSPECT_METHODS(IIPInformation, ip)
static HRESULT STDMETHODCALLTYPE ip_adapter(IIPInformation *s, INetworkAdapter **out) {
    CHECK_OUT(out);
    return make_net_object(&((IpInfo *)owner(s))->info, adapter_bindings, 1, ADAPTER_NAME, &iid_adapter, (void **)out);
}
static HRESULT STDMETHODCALLTYPE ip_prefix(IIPInformation *s, __FIReference_1_BYTE **out) {
    CHECK_OUT(out);
    *out = NULL;
    ByteRef *r = make_object(sizeof(ByteRef), byte_bindings, 1, L"Windows.Foundation.IReference`1<UInt8>", NULL);
    if (!r)
        return E_OUTOFMEMORY;
    r->value = ((IpInfo *)owner(s))->prefix;
    return publish(&r->base, &iid_reference_byte, (void **)out);
}
static const IIPInformationVtbl ip_vt = {INSPECT_SLOTS(ip), ip_adapter, ip_prefix};
static const Binding ip_bindings[] = {{&iid_ip, &ip_vt}};

/* 位址字串正規化為 InetNtop 形式；網域名稱轉小寫。 */
static HostNameType classify_host(const WCHAR *text, UINT32 length, WCHAR *canonical, UINT32 capacity) {
    WCHAR buffer[260];
    UINT32 n = length < ARRAYSIZE(buffer) - 1 ? length : ARRAYSIZE(buffer) - 1;
    copy_bytes(buffer, text, n * sizeof(WCHAR));
    buffer[n] = 0;
    IN_ADDR v4;
    IN6_ADDR v6;
    if (n == length && InetPtonW(AF_INET, buffer, &v4) == 1 && InetNtopW(AF_INET, &v4, canonical, capacity))
        return HostNameType_Ipv4;
    WCHAR *inner = buffer;
    if (n >= 2 && buffer[0] == L'[' && buffer[n - 1] == L']') {
        buffer[n - 1] = 0;
        inner = buffer + 1;
    }
    if (n == length && InetPtonW(AF_INET6, inner, &v6) == 1 && InetNtopW(AF_INET6, &v6, canonical, capacity))
        return HostNameType_Ipv6;
    UINT32 i = 0;
    for (; i < length && i + 1 < capacity; ++i)
        canonical[i] = text[i] >= L'A' && text[i] <= L'Z' ? (WCHAR)(text[i] + 32) : text[i];
    canonical[i] = 0;
    return HostNameType_DomainName;
}
static const IHostNameVtbl host_vt;
static const Binding host_bindings[] = {{&iid_host, &host_vt}};
static HRESULT make_host(const WCHAR *text, UINT32 length, IUnknown *ip, IHostName **out) {
    *out = NULL;
    if (!length) {
        if (ip)
            IUnknown_Release(ip);
        return E_INVALIDARG;
    }
    Host *h = make_object(sizeof(Host), host_bindings, 1, L"Windows.Networking.HostName", destroy_host);
    if (!h) {
        if (ip)
            IUnknown_Release(ip);
        return E_OUTOFMEMORY;
    }
    h->ip = ip;
    WCHAR canonical[260];
    h->type = classify_host(text, length, canonical, ARRAYSIZE(canonical));
    HRESULT hr = WindowsCreateString(text, length, &h->raw);
    if (SUCCEEDED(hr))
        hr = make_string(canonical, &h->canonical);
    if (FAILED(hr)) {
        drop(&h->base);
        return hr;
    }
    return publish(&h->base, &iid_host, (void **)out);
}
INSPECT_METHODS(IHostName, host)
static HRESULT STDMETHODCALLTYPE host_ip(IHostName *s, IIPInformation **out) {
    CHECK_OUT(out);
    Host *h = (Host *)owner(s);
    *out = NULL;
    return h->ip ? IUnknown_QueryInterface(h->ip, &iid_ip, (void **)out) : S_OK;
}
static HRESULT STDMETHODCALLTYPE host_raw(IHostName *s, HSTRING *out) {
    CHECK_OUT(out);
    return WindowsDuplicateString(((Host *)owner(s))->raw, out);
}
static HRESULT STDMETHODCALLTYPE host_canonical(IHostName *s, HSTRING *out) {
    CHECK_OUT(out);
    return WindowsDuplicateString(((Host *)owner(s))->canonical, out);
}
static HRESULT STDMETHODCALLTYPE host_type(IHostName *s, HostNameType *out) {
    CHECK_OUT(out);
    *out = ((Host *)owner(s))->type;
    return S_OK;
}
static INT32 compare_canonical(HSTRING a, HSTRING b) {
    UINT32 na = 0, nb = 0;
    const WCHAR *pa = WindowsGetStringRawBuffer(a, &na), *pb = WindowsGetStringRawBuffer(b, &nb);
    int order = CompareStringOrdinal(pa, (int)na, pb, (int)nb, TRUE);
    return order == CSTR_LESS_THAN ? -1 : order == CSTR_GREATER_THAN ? 1 : 0;
}
static HRESULT STDMETHODCALLTYPE host_equal(IHostName *s, IHostName *other, boolean *equal) {
    CHECK_OUT(equal);
    *equal = FALSE;
    if (!other)
        return E_INVALIDARG;
    HSTRING canonical = NULL;
    HRESULT hr = IHostName_get_CanonicalName(other, &canonical);
    if (FAILED(hr))
        return hr;
    *equal = !compare_canonical(((Host *)owner(s))->canonical, canonical);
    WindowsDeleteString(canonical);
    return S_OK;
}
static const IHostNameVtbl host_vt = {INSPECT_SLOTS(host), host_ip,   host_raw,   host_raw,
                                      host_canonical,      host_type, host_equal};

static HRESULT host_names(void **out) {
    *out = NULL;
    IP_ADAPTER_ADDRESSES *list = adapter_list();
    UINT32 capacity = 1;
    for (IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next)
        if (usable_adapter(a))
            for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next)
                ++capacity;
    void **items = alloc_zero(capacity * sizeof(void *));
    if (!items) {
        dispose_memory(list);
        return E_OUTOFMEMORY;
    }
    UINT32 n = 0;
    HRESULT hr = S_OK;
    WCHAR text[260];
    DWORD size = ARRAYSIZE(text);
    if (GetComputerNameExW(ComputerNameDnsHostname, text, &size) && size)
        hr = make_host(text, size, NULL, (IHostName **)&items[n++]);
    for (IP_ADAPTER_ADDRESSES *a = list; a && SUCCEEDED(hr); a = a->Next) {
        if (!usable_adapter(a))
            continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u && SUCCEEDED(hr); u = u->Next) {
            const SOCKADDR *address = u->Address.lpSockaddr;
            if (!address || (address->sa_family != AF_INET && address->sa_family != AF_INET6))
                continue;
            const void *raw = address->sa_family == AF_INET ? (const void *)&((const SOCKADDR_IN *)address)->sin_addr
                                                            : (const void *)&((const SOCKADDR_IN6 *)address)->sin6_addr;
            if (!InetNtopW(address->sa_family, raw, text, ARRAYSIZE(text)))
                continue;
            IpInfo *info = make_object(sizeof(IpInfo), ip_bindings, 1, L"Windows.Networking.Connectivity.IPInformation", NULL);
            if (!info) {
                hr = E_OUTOFMEMORY;
                break;
            }
            describe(a, &info->info);
            info->prefix = u->OnLinkPrefixLength;
            hr = make_host(text, (UINT32)lstrlenW(text), (IUnknown *)&info->base.view[0], (IHostName **)&items[n]);
            if (SUCCEEDED(hr))
                ++n;
        }
    }
    dispose_memory(list);
    if (FAILED(hr)) {
        while (n)
            release_item(FALSE, items[--n]);
        dispose_memory(items);
        return hr;
    }
    return make_vector(&vt_host, items, n, out);
}

/* ---- EndpointPair ---- */
typedef struct {
    Object base;
    SRWLOCK lock;
    IHostName *local_host, *remote_host;
    HSTRING local_service, remote_service;
} Pair;
static void destroy_pair(Object *o) {
    Pair *p = (Pair *)o;
    if (p->local_host)
        IHostName_Release(p->local_host);
    if (p->remote_host)
        IHostName_Release(p->remote_host);
    WindowsDeleteString(p->local_service);
    WindowsDeleteString(p->remote_service);
}
INSPECT_METHODS(IEndpointPair, pair_view)
static HRESULT get_host(Pair *p, IHostName **slot, IHostName **out) {
    CHECK_OUT(out);
    AcquireSRWLockShared(&p->lock);
    *out = *slot;
    if (*out)
        IHostName_AddRef(*out);
    ReleaseSRWLockShared(&p->lock);
    return S_OK;
}
static HRESULT put_host(Pair *p, IHostName **slot, IHostName *value) {
    if (value)
        IHostName_AddRef(value);
    AcquireSRWLockExclusive(&p->lock);
    IHostName *old = *slot;
    *slot = value;
    ReleaseSRWLockExclusive(&p->lock);
    if (old)
        IHostName_Release(old);
    return S_OK;
}
static HRESULT get_service(Pair *p, HSTRING *slot, HSTRING *out) {
    CHECK_OUT(out);
    AcquireSRWLockShared(&p->lock);
    HRESULT hr = WindowsDuplicateString(*slot, out);
    ReleaseSRWLockShared(&p->lock);
    return hr;
}
static HRESULT put_service(Pair *p, HSTRING *slot, HSTRING value) {
    HSTRING copy = NULL;
    HRESULT hr = WindowsDuplicateString(value, &copy);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&p->lock);
    HSTRING old = *slot;
    *slot = copy;
    ReleaseSRWLockExclusive(&p->lock);
    WindowsDeleteString(old);
    return S_OK;
}
#define PAIR(s) ((Pair *)owner(s))
static HRESULT STDMETHODCALLTYPE pair_get_lh(IEndpointPair *s, IHostName **v) { return get_host(PAIR(s), &PAIR(s)->local_host, v); }
static HRESULT STDMETHODCALLTYPE pair_put_lh(IEndpointPair *s, IHostName *v) { return put_host(PAIR(s), &PAIR(s)->local_host, v); }
static HRESULT STDMETHODCALLTYPE pair_get_ls(IEndpointPair *s, HSTRING *v) { return get_service(PAIR(s), &PAIR(s)->local_service, v); }
static HRESULT STDMETHODCALLTYPE pair_put_ls(IEndpointPair *s, HSTRING v) { return put_service(PAIR(s), &PAIR(s)->local_service, v); }
static HRESULT STDMETHODCALLTYPE pair_get_rh(IEndpointPair *s, IHostName **v) { return get_host(PAIR(s), &PAIR(s)->remote_host, v); }
static HRESULT STDMETHODCALLTYPE pair_put_rh(IEndpointPair *s, IHostName *v) { return put_host(PAIR(s), &PAIR(s)->remote_host, v); }
static HRESULT STDMETHODCALLTYPE pair_get_rs(IEndpointPair *s, HSTRING *v) { return get_service(PAIR(s), &PAIR(s)->remote_service, v); }
static HRESULT STDMETHODCALLTYPE pair_put_rs(IEndpointPair *s, HSTRING v) { return put_service(PAIR(s), &PAIR(s)->remote_service, v); }
static const IEndpointPairVtbl pair_vt = {INSPECT_SLOTS(pair_view), pair_get_lh, pair_put_lh, pair_get_ls, pair_put_ls,
                                          pair_get_rh,              pair_put_rh, pair_get_rs, pair_put_rs};
static const Binding pair_bindings[] = {{&iid_pair, &pair_vt}};

/* ---- ProxyConfiguration ---- */
typedef struct {
    Object base;
    boolean direct;
    IUnknown *uris;
} Proxy;
static void destroy_proxy(Object *o) {
    if (((Proxy *)o)->uris)
        IUnknown_Release(((Proxy *)o)->uris);
}
INSPECT_METHODS(IProxyConfiguration, proxy)
static HRESULT STDMETHODCALLTYPE proxy_uris(IProxyConfiguration *s, void **out) {
    CHECK_OUT(out);
    return IUnknown_QueryInterface(((Proxy *)owner(s))->uris, &vv_uri, out);
}
static HRESULT STDMETHODCALLTYPE proxy_direct(IProxyConfiguration *s, boolean *out) {
    CHECK_OUT(out);
    *out = ((Proxy *)owner(s))->direct;
    return S_OK;
}
static const IProxyConfigurationVtbl proxy_vt = {INSPECT_SLOTS(proxy), (void *)proxy_uris, proxy_direct};
static const Binding proxy_bindings[] = {{&iid_proxy, &proxy_vt}};
/* 依使用者的 WinHTTP／IE 代理設定（與 WinHttpGetIEProxyConfigForCurrentUser 相同來源）建立 Uri 清單。 */
static HRESULT proxy_configuration(void **out) {
    *out = NULL;
    Proxy *p = make_object(sizeof(Proxy), proxy_bindings, 1, L"Windows.Networking.Connectivity.ProxyConfiguration", destroy_proxy);
    if (!p)
        return E_OUTOFMEMORY;
    p->direct = TRUE;
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG config = {0};
    void **items = NULL;
    UINT32 n = 0;
    if (WinHttpGetIEProxyConfigForCurrentUser(&config) && config.lpszProxy && config.lpszProxy[0]) {
        p->direct = FALSE;
        IActivationFactory *factory = NULL;
        HSTRING_HEADER header;
        HSTRING name;
        static const WCHAR uri_class[] = L"Windows.Foundation.Uri";
        UINT32 count = 1;
        for (const WCHAR *c = config.lpszProxy; *c; ++c)
            count += *c == L';' || *c == L' ';
        items = alloc_zero(count * sizeof(void *));
        if (items && SUCCEEDED(WindowsCreateStringReference(uri_class, ARRAYSIZE(uri_class) - 1, &header, &name)) &&
            SUCCEEDED(RoGetActivationFactory(name, &iid_uri_factory, (void **)&factory))) {
            /* 清單格式：「[scheme=]host:port」以分號或空白分隔。 */
            for (const WCHAR *c = config.lpszProxy; *c && n < count;) {
                while (*c == L';' || *c == L' ')
                    ++c;
                const WCHAR *start = c;
                while (*c && *c != L';' && *c != L' ')
                    ++c;
                if (c == start)
                    continue;
                const WCHAR *eq = start;
                while (eq < c && *eq != L'=')
                    ++eq;
                if (eq < c)
                    start = eq + 1;
                WCHAR text[300] = L"http://";
                UINT32 length = 7;
                BOOL has_scheme = FALSE;
                for (const WCHAR *k = start; k + 2 < c; ++k)
                    if (k[0] == L':' && k[1] == L'/' && k[2] == L'/')
                        has_scheme = TRUE;
                if (has_scheme)
                    length = 0;
                for (const WCHAR *k = start; k < c && length + 1 < ARRAYSIZE(text); ++k)
                    text[length++] = *k;
                text[length] = 0;
                HSTRING value = NULL;
                IUnknown *uri = NULL;
                typedef HRESULT(STDMETHODCALLTYPE * CreateUri)(void *, HSTRING, IUnknown **);
                if (SUCCEEDED(WindowsCreateString(text, length, &value)) &&
                    SUCCEEDED(((CreateUri)((void **)*(void **)factory)[6])(factory, value, &uri)) && uri)
                    items[n++] = uri;
                WindowsDeleteString(value);
            }
            IActivationFactory_Release(factory);
        }
    }
    if (config.lpszProxy)
        GlobalFree(config.lpszProxy);
    if (config.lpszProxyBypass)
        GlobalFree(config.lpszProxyBypass);
    if (config.lpszAutoConfigUrl)
        GlobalFree(config.lpszAutoConfigUrl);
    HRESULT hr = make_vector(&vt_uri, items, n, (void **)&p->uris);
    if (FAILED(hr)) {
        drop(&p->base);
        return hr;
    }
    return publish(&p->base, &iid_proxy, out);
}

/* ---- NetworkStatusChanged：所有 NetworkInformation 工廠共用同一事件來源 ---- */
typedef struct {
    INT64 token;
    INetworkStatusChangedEventHandler *handler;
} Subscription;
static SRWLOCK subscription_lock = SRWLOCK_INIT;
static Subscription *subscriptions;
static UINT32 subscription_count, subscription_capacity;
static INT64 next_token = 1;
static HANDLE change_notification;
static VOID WINAPI interface_changed(PVOID context, PMIB_IPINTERFACE_ROW row, MIB_NOTIFICATION_TYPE type) {
    (void)context;
    (void)row;
    if (type == MibInitialNotification)
        return;
    AcquireSRWLockShared(&subscription_lock);
    UINT32 n = subscription_count;
    INetworkStatusChangedEventHandler **handlers = n ? alloc_zero(n * sizeof(*handlers)) : NULL;
    for (UINT32 i = 0; handlers && i < n; ++i) {
        handlers[i] = subscriptions[i].handler;
        INetworkStatusChangedEventHandler_AddRef(handlers[i]);
    }
    ReleaseSRWLockShared(&subscription_lock);
    /* 在 IP Helper 通知執行緒（MTA）呼叫，不持鎖以允許處理常式重入。 */
    for (UINT32 i = 0; handlers && i < n; ++i) {
        INetworkStatusChangedEventHandler_Invoke(handlers[i], NULL);
        INetworkStatusChangedEventHandler_Release(handlers[i]);
    }
    dispose_memory(handlers);
}

/* ---- NetworkInformation 工廠 ---- */
INSPECT_METHODS(IActivationFactory, activation)
INSPECT_METHODS(INetworkInformationStatics, statics)
static HRESULT STDMETHODCALLTYPE activation_none(IActivationFactory *s, IInspectable **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    return E_NOTIMPL; /* 靜態類別或需要引數的類別沒有預設建構子。 */
}
static HRESULT STDMETHODCALLTYPE statics_profiles(INetworkInformationStatics *s, void **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    NetInfo *infos = NULL;
    UINT32 count = 0;
    HRESULT hr = collect_networks(&infos, &count);
    if (FAILED(hr))
        return hr;
    void **items = count ? alloc_zero(count * sizeof(void *)) : NULL;
    if (count && !items)
        hr = E_OUTOFMEMORY;
    UINT32 n = 0;
    for (; SUCCEEDED(hr) && n < count; ++n)
        hr = make_profile(&infos[n], &items[n]);
    dispose_memory(infos);
    if (FAILED(hr)) {
        for (UINT32 i = 0; items && i < count; ++i)
            release_item(FALSE, items[i]);
        dispose_memory(items);
        return hr;
    }
    return make_vector(&vt_profile, items, count, out);
}
static HRESULT STDMETHODCALLTYPE statics_internet(INetworkInformationStatics *s, IConnectionProfile **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    NetInfo *infos = NULL;
    UINT32 count = 0;
    HRESULT hr = collect_networks(&infos, &count);
    if (FAILED(hr))
        return hr;
    const int index = internet_index(infos, count);
    if (index >= 0)
        hr = make_profile(&infos[index], (void **)out);
    dispose_memory(infos);
    return hr; /* 沒有網際網路連線時回傳 S_OK 與 null。 */
}
static HRESULT STDMETHODCALLTYPE statics_lan(INetworkInformationStatics *s, void **out) {
    (void)s;
    CHECK_OUT(out);
    /* LAN 識別來自 802.1X／LLDP 交換器資訊，虛擬介面卡沒有。 */
    return make_vector(&vt_lan, NULL, 0, out);
}
static HRESULT STDMETHODCALLTYPE statics_hosts(INetworkInformationStatics *s, void **out) {
    (void)s;
    CHECK_OUT(out);
    return host_names(out);
}
static HRESULT STDMETHODCALLTYPE statics_proxy(INetworkInformationStatics *s, IUriRuntimeClass *uri, void **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    if (!uri)
        return E_INVALIDARG;
    IUnknown *configuration = NULL;
    HRESULT hr = proxy_configuration((void **)&configuration);
    if (FAILED(hr))
        return hr;
    return make_async(&ao_proxy, L"Windows.Foundation.IAsyncOperation`1<Windows.Networking.Connectivity.ProxyConfiguration>",
                      configuration, out);
}
static HRESULT STDMETHODCALLTYPE statics_sorted(INetworkInformationStatics *s, __FIIterable_1_Windows__CNetworking__CEndpointPair *pairs,
                                                HostNameSortOptions options, void **out) {
    (void)s;
    (void)options;
    CHECK_OUT(out);
    *out = NULL;
    if (!pairs)
        return E_INVALIDARG;
    __FIIterator_1_Windows__CNetworking__CEndpointPair *it = NULL;
    HRESULT hr = __FIIterable_1_Windows__CNetworking__CEndpointPair_First(pairs, &it);
    if (FAILED(hr))
        return hr;
    UINT32 n = 0, capacity = 0;
    void **items = NULL;
    boolean has = FALSE;
    hr = __FIIterator_1_Windows__CNetworking__CEndpointPair_get_HasCurrent(it, &has);
    while (SUCCEEDED(hr) && has) {
        if (n == capacity) {
            UINT32 grow = capacity ? capacity * 2 : 8;
            void **next = alloc_zero(grow * sizeof(void *));
            if (!next) {
                hr = E_OUTOFMEMORY;
                break;
            }
            if (items)
                copy_bytes(next, items, n * sizeof(void *));
            dispose_memory(items);
            items = next;
            capacity = grow;
        }
        IEndpointPair *entry = NULL;
        hr = __FIIterator_1_Windows__CNetworking__CEndpointPair_get_Current(it, &entry);
        if (SUCCEEDED(hr)) {
            items[n++] = entry;
            hr = __FIIterator_1_Windows__CNetworking__CEndpointPair_MoveNext(it, &has);
        }
    }
    __FIIterator_1_Windows__CNetworking__CEndpointPair_Release(it);
    if (FAILED(hr)) {
        while (n)
            release_item(FALSE, items[--n]);
        dispose_memory(items);
        return hr;
    }
    /* 端點都是本機可達的候選：維持呼叫端順序（Windows 只在偏好度不同時重新排序）。 */
    return make_vector(&vt_pair, items, n, out);
}
static HRESULT STDMETHODCALLTYPE statics_subscribe(INetworkInformationStatics *s, INetworkStatusChangedEventHandler *handler,
                                             EventRegistrationToken *token) {
    (void)s;
    CHECK_OUT(token);
    token->value = 0;
    if (!handler)
        return E_INVALIDARG;
    HRESULT hr = S_OK;
    AcquireSRWLockExclusive(&subscription_lock);
    if (subscription_count == subscription_capacity) {
        UINT32 grow = subscription_capacity ? subscription_capacity * 2 : 4;
        Subscription *next = alloc_zero(grow * sizeof(Subscription));
        if (next) {
            if (subscriptions)
                copy_bytes(next, subscriptions, subscription_count * sizeof(Subscription));
            dispose_memory(subscriptions);
            subscriptions = next;
            subscription_capacity = grow;
        } else
            hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr) && !change_notification) {
        DWORD error = NotifyIpInterfaceChange(AF_UNSPEC, interface_changed, NULL, FALSE, &change_notification);
        if (error != NO_ERROR) {
            change_notification = NULL;
            hr = HRESULT_FROM_WIN32(error);
        }
    }
    if (SUCCEEDED(hr)) {
        INetworkStatusChangedEventHandler_AddRef(handler);
        token->value = next_token++;
        subscriptions[subscription_count++] = (Subscription){token->value, handler};
    }
    ReleaseSRWLockExclusive(&subscription_lock);
    return hr;
}
static HRESULT STDMETHODCALLTYPE statics_unsubscribe(INetworkInformationStatics *s, EventRegistrationToken token) {
    (void)s;
    INetworkStatusChangedEventHandler *handler = NULL;
    HANDLE notification = NULL;
    AcquireSRWLockExclusive(&subscription_lock);
    for (UINT32 i = 0; i < subscription_count; ++i)
        if (subscriptions[i].token == token.value) {
            handler = subscriptions[i].handler;
            subscriptions[i] = subscriptions[--subscription_count];
            break;
        }
    if (!subscription_count && change_notification) {
        notification = change_notification;
        change_notification = NULL;
    }
    ReleaseSRWLockExclusive(&subscription_lock);
    if (notification)
        CancelMibChangeNotify2(notification);
    if (handler)
        INetworkStatusChangedEventHandler_Release(handler);
    return S_OK; /* 未知的 token 依 WinRT 事件慣例忽略。 */
}
static const IActivationFactoryVtbl activation_none_vt = {INSPECT_SLOTS(activation), activation_none};
static const INetworkInformationStaticsVtbl statics_vt = {INSPECT_SLOTS(statics), (void *)statics_profiles, statics_internet,
                                                          (void *)statics_lan,     (void *)statics_hosts,    (void *)statics_proxy,
                                                          (void *)statics_sorted,  statics_subscribe,              statics_unsubscribe};
static const Binding network_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_statics, &statics_vt}};

/* ---- HostName／EndpointPair 工廠 ---- */
INSPECT_METHODS(IHostNameFactory, host_factory)
INSPECT_METHODS(IHostNameStatics, host_statics)
static HRESULT STDMETHODCALLTYPE host_create(IHostNameFactory *s, HSTRING name, IHostName **out) {
    (void)s;
    CHECK_OUT(out);
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
    return make_host(text, length, NULL, out);
}
static HRESULT STDMETHODCALLTYPE host_compare(IHostNameStatics *s, HSTRING a, HSTRING b, INT32 *result) {
    (void)s;
    CHECK_OUT(result);
    *result = 0;
    WCHAR ca[260], cb[260];
    UINT32 na = 0, nb = 0;
    const WCHAR *pa = WindowsGetStringRawBuffer(a, &na), *pb = WindowsGetStringRawBuffer(b, &nb);
    if (!na || !nb)
        return E_INVALIDARG;
    classify_host(pa, na, ca, ARRAYSIZE(ca));
    classify_host(pb, nb, cb, ARRAYSIZE(cb));
    int order = CompareStringOrdinal(ca, -1, cb, -1, TRUE);
    *result = order == CSTR_LESS_THAN ? -1 : order == CSTR_GREATER_THAN ? 1 : 0;
    return S_OK;
}
static const IHostNameFactoryVtbl host_factory_vt = {INSPECT_SLOTS(host_factory), host_create};
static const IHostNameStaticsVtbl host_statics_vt = {INSPECT_SLOTS(host_statics), host_compare};
static const Binding host_factory_bindings[] = {
    {&iid_activation, &activation_none_vt}, {&iid_host_factory, &host_factory_vt}, {&iid_host_statics, &host_statics_vt}};
INSPECT_METHODS(IEndpointPairFactory, pair_factory)
static HRESULT STDMETHODCALLTYPE pair_create(IEndpointPairFactory *s, IHostName *local_host, HSTRING local_service,
                                             IHostName *remote_host, HSTRING remote_service, IEndpointPair **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    Pair *p = make_object(sizeof(Pair), pair_bindings, 1, L"Windows.Networking.EndpointPair", destroy_pair);
    if (!p)
        return E_OUTOFMEMORY;
    InitializeSRWLock(&p->lock);
    put_host(p, &p->local_host, local_host);
    put_host(p, &p->remote_host, remote_host);
    HRESULT hr = put_service(p, &p->local_service, local_service);
    if (SUCCEEDED(hr))
        hr = put_service(p, &p->remote_service, remote_service);
    if (FAILED(hr)) {
        drop(&p->base);
        return hr;
    }
    return publish(&p->base, &iid_pair, (void **)out);
}
static const IEndpointPairFactoryVtbl pair_factory_vt = {INSPECT_SLOTS(pair_factory), pair_create};
static const Binding pair_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_pair_factory, &pair_factory_vt}};

/* ---- EasClientDeviceInformation ---- */
typedef struct {
    Object base;
    GUID id;
    WCHAR friendly[260], manufacturer[128], product[128], sku[128], hardware[128], firmware[128];
} Device;
INSPECT_METHODS(IEasClientDeviceInformation, eas)
INSPECT_METHODS(IEasClientDeviceInformation2, eas2)
#define DEVICE(s) ((Device *)owner(s))
static HRESULT STDMETHODCALLTYPE eas_id(IEasClientDeviceInformation *s, GUID *out) {
    CHECK_OUT(out);
    *out = DEVICE(s)->id;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE eas_os(IEasClientDeviceInformation *s, HSTRING *out) {
    (void)s;
    return make_string(L"WINDOWS", out);
}
static HRESULT STDMETHODCALLTYPE eas_friendly(IEasClientDeviceInformation *s, HSTRING *out) { return make_string(DEVICE(s)->friendly, out); }
static HRESULT STDMETHODCALLTYPE eas_manufacturer(IEasClientDeviceInformation *s, HSTRING *out) {
    return make_string(DEVICE(s)->manufacturer, out);
}
static HRESULT STDMETHODCALLTYPE eas_product(IEasClientDeviceInformation *s, HSTRING *out) { return make_string(DEVICE(s)->product, out); }
static HRESULT STDMETHODCALLTYPE eas_sku(IEasClientDeviceInformation *s, HSTRING *out) { return make_string(DEVICE(s)->sku, out); }
static HRESULT STDMETHODCALLTYPE eas2_hardware(IEasClientDeviceInformation2 *s, HSTRING *out) { return make_string(DEVICE(s)->hardware, out); }
static HRESULT STDMETHODCALLTYPE eas2_firmware(IEasClientDeviceInformation2 *s, HSTRING *out) { return make_string(DEVICE(s)->firmware, out); }
static const IEasClientDeviceInformationVtbl eas_vt = {INSPECT_SLOTS(eas), eas_id,      eas_os, eas_friendly,
                                                       eas_manufacturer,   eas_product, eas_sku};
static const IEasClientDeviceInformation2Vtbl eas2_vt = {INSPECT_SLOTS(eas2), eas2_hardware, eas2_firmware};
static const Binding eas_bindings[] = {{&iid_eas, &eas_vt}, {&iid_eas2, &eas2_vt}};
/* 取 SMBIOS 結構的第 index 個字串（1 起算）。 */
static void smbios_string(const BYTE *entry, const BYTE *end, BYTE index, WCHAR *out, UINT32 capacity) {
    out[0] = 0;
    if (!index)
        return;
    const BYTE *p = entry + entry[1];
    for (BYTE n = 1; p < end && *p; ++n) {
        const BYTE *start = p;
        while (p < end && *p)
            ++p;
        if (n == index) {
            int length = MultiByteToWideChar(CP_UTF8, 0, (const char *)start, (int)(p - start), out, (int)capacity - 1);
            out[length > 0 ? length : 0] = 0;
            while (length > 0 && out[length - 1] == L' ')
                out[--length] = 0;
            return;
        }
        ++p;
    }
}
static void read_firmware(Device *d, BYTE uuid[16]) {
    UINT size = GetSystemFirmwareTable(0x52534d42, 0, NULL, 0);
    if (size < 8 || size > (1U << 24))
        return;
    BYTE *table = alloc_zero(size);
    if (!table)
        return;
    if (GetSystemFirmwareTable(0x52534d42, 0, table, size) == size) {
        DWORD length = *(const DWORD *)(table + 4);
        const BYTE *p = table + 8, *end = table + 8 + (length < size - 8 ? length : size - 8);
        while (p + 4 <= end && p[1] >= 4 && p + p[1] <= end) {
            const BYTE *next = p + p[1];
            while (next + 1 < end && (next[0] || next[1]))
                ++next;
            next += 2;
            if (p[0] == 0 && p[1] > 5)
                smbios_string(p, end, p[5], d->firmware, ARRAYSIZE(d->firmware));
            if (p[0] == 1) {
                if (p[1] > 6) {
                    smbios_string(p, end, p[4], d->manufacturer, ARRAYSIZE(d->manufacturer));
                    smbios_string(p, end, p[5], d->product, ARRAYSIZE(d->product));
                    smbios_string(p, end, p[6], d->hardware, ARRAYSIZE(d->hardware));
                }
                if (p[1] >= 0x18)
                    copy_bytes(uuid, p + 8, 16);
                if (p[1] > 0x19)
                    smbios_string(p, end, p[0x19], d->sku, ARRAYSIZE(d->sku));
            }
            if (p[0] == 127)
                break;
            p = next;
        }
    }
    dispose_memory(table);
}
static HRESULT STDMETHODCALLTYPE eas_activate(IActivationFactory *s, IInspectable **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    Device *d = make_object(sizeof(Device), eas_bindings, 2, L"Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation", NULL);
    if (!d)
        return E_OUTOFMEMORY;
    DWORD size = ARRAYSIZE(d->friendly);
    if (!GetComputerNameExW(ComputerNameDnsHostname, d->friendly, &size))
        d->friendly[0] = 0;
    BYTE uuid[16] = {0};
    read_firmware(d, uuid);
    /* 裝置識別：以 MachineGuid（沒有時用 SMBIOS UUID）導出，同一台機器穩定不變。 */
    WCHAR machine[64] = {0};
    DWORD bytes = sizeof(machine);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, NULL, machine, &bytes) == ERROR_SUCCESS)
        d->id = derive_guid(machine, (SIZE_T)lstrlenW(machine) * sizeof(WCHAR), 3);
    else
        d->id = derive_guid(uuid, sizeof(uuid), 3);
    return publish(&d->base, &iid_inspectable, (void **)out);
}
static const IActivationFactoryVtbl eas_factory_vt = {INSPECT_SLOTS(activation), eas_activate};
static const Binding eas_factory_bindings[] = {{&iid_activation, &eas_factory_vt}};

#include "guest_winrt_system_crypto.inc"
#include "guest_winrt_system_settings.inc"
#include "guest_winrt_speech.inc"
#include "guest_winrt_dispatcher_queue.inc"
#include "guest_winrt_direct3d.inc"

/* ---- 匯出 ---- */
typedef struct {
    const WCHAR *name;
    const Binding *bindings;
    unsigned count;
} ClassEntry;
static const ClassEntry classes[] = {
    {L"Windows.Networking.Connectivity.NetworkInformation", network_factory_bindings, ARRAYSIZE(network_factory_bindings)},
    {L"Windows.Networking.HostName", host_factory_bindings, ARRAYSIZE(host_factory_bindings)},
    {L"Windows.Networking.EndpointPair", pair_factory_bindings, ARRAYSIZE(pair_factory_bindings)},
    {L"Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation", eas_factory_bindings,
     ARRAYSIZE(eas_factory_bindings)},
    {L"Windows.Security.Cryptography.Core.HashAlgorithmProvider", hash_factory_bindings, ARRAYSIZE(hash_factory_bindings)},
    {L"Windows.Security.Cryptography.Core.HashAlgorithmNames", hash_names_bindings, ARRAYSIZE(hash_names_bindings)},
    {L"Windows.Security.Cryptography.CryptographicBuffer", crypt_buffer_bindings, ARRAYSIZE(crypt_buffer_bindings)},
    {L"Windows.System.Profile.AnalyticsInfo", analytics_factory_bindings, ARRAYSIZE(analytics_factory_bindings)},
    {L"Windows.System.UserProfile.GlobalizationPreferences", globalization_factory_bindings, ARRAYSIZE(globalization_factory_bindings)},
    {L"Windows.UI.ViewManagement.AccessibilitySettings", accessibility_factory_bindings, ARRAYSIZE(accessibility_factory_bindings)},
    {L"Windows.Media.ClosedCaptioning.ClosedCaptionProperties", caption_factory_bindings, ARRAYSIZE(caption_factory_bindings)},
    {L"Windows.ApplicationModel.Package", package_factory_bindings, ARRAYSIZE(package_factory_bindings)},
    {L"Windows.System.Threading.ThreadPool", thread_pool_factory_bindings, ARRAYSIZE(thread_pool_factory_bindings)},
    {L"Windows.Media.SpeechSynthesis.SpeechSynthesizer", speech_factory_bindings, ARRAYSIZE(speech_factory_bindings)},
    {L"Windows.System.DispatcherQueue", dispatcher_queue_factory_bindings, ARRAYSIZE(dispatcher_queue_factory_bindings)},
    {L"Windows.System.DispatcherQueueController", dispatcher_controller_factory_bindings, ARRAYSIZE(dispatcher_controller_factory_bindings)},
};
HRESULT WINAPI DllGetActivationFactory(HSTRING id, IActivationFactory **out) {
    CHECK_OUT(out);
    *out = NULL;
    UINT32 length = 0;
    const WCHAR *name = WindowsGetStringRawBuffer(id, &length);
    for (unsigned i = 0; i < ARRAYSIZE(classes); ++i) {
        if ((UINT32)lstrlenW(classes[i].name) != length || __builtin_memcmp(name, classes[i].name, length * sizeof(WCHAR)))
            continue;
        Object *o = make_object(sizeof(Object), classes[i].bindings, classes[i].count, classes[i].name, NULL);
        if (!o)
            return E_OUTOFMEMORY;
        *out = (IActivationFactory *)&o->view[0];
        return S_OK;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}
HRESULT WINAPI DllCanUnloadNow(void) {
    AcquireSRWLockShared(&subscription_lock);
    BOOL busy = subscription_count || InterlockedCompareExchange(&objects, 0, 0);
    ReleaseSRWLockShared(&subscription_lock);
    return busy ? S_FALSE : S_OK;
}
