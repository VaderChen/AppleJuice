/* Windows.Foundation.PropertyValue 的客體 COM 工廠。純量與陣列不可變，
   IPropertyValue 與 IReference 皆指向同一份配置，由 resident AOT 執行。 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <stdint.h>
#include "winrt_property_abi.h"
#include "guest_winrt_ftm.h"

typedef struct PvInstance PvInstance;
typedef struct { const void *vtable; PvInstance *owner; } PvView;
struct PvInstance {
    PvView primary, secondary;
    volatile LONG refs;
    IUnknown *marshal;
    int kind;
    UINT32 count;
    _Alignas(8) BYTE data[];
};

enum { PvFactory = -1 };
static const PvValueVtbl value_vtable;
static const PvStaticsVtbl statics_vtable;
static const IActivationFactoryVtbl activation_vtable;
static const void *const scalar_reference_vtable[];
static const void *const array_reference_vtable[];
static PvInstance *current_factory;
static SRWLOCK factory_lock = SRWLOCK_INIT;
static volatile LONG live_objects;
static const GUID property_iid = {0x4bd682dd,0x7554,0x40e9,{0x9a,0x9b,0x82,0x65,0x4e,0xde,0x7e,0x62}};
static const GUID inspectable_iid = {0xaf86e2e0,0xb12d,0x4c6a,{0x9c,0x5a,0xd7,0xaa,0x65,0x10,0x1e,0x90}};
static const GUID activation_iid = {0x35,0,0,{0xc0,0,0,0,0,0,0,0x46}};

typedef struct { unsigned width; const WCHAR *scalar_name, *array_name; } PvTypeInfo;
static const PvTypeInfo info[PropertyType_Rect + 1] = {
#define PV_TYPE(tag, ctype, signature, name) \
    [PropertyType_##tag] = {sizeof(ctype), L"Windows.Foundation.IReference`1<" L##name L">", \
                            L"Windows.Foundation.IReferenceArray`1<" L##name L">"},
#define PV_OBJECT PV_TYPE
#include "winrt_property_types.inc"
#undef PV_OBJECT
#undef PV_TYPE
};

static int numeric(unsigned kind) { return kind >= PropertyType_UInt8 && kind <= PropertyType_Double; }
static const GUID *reference_iid(unsigned kind) {
    return kind >= PvArray ? &pv_array_iid[kind - PvArray] : &pv_scalar_iid[kind];
}
static int same_iid(REFIID a, REFIID b) { return !__builtin_memcmp(a, b, sizeof(GUID)); }
static ULONG addref(PvInstance *box) { return InterlockedIncrement(&box->refs); }
static ULONG release(PvInstance *box) {
    BOOL factory = box->kind == PvFactory;
    if (factory) AcquireSRWLockExclusive(&factory_lock);
    LONG remain = InterlockedDecrement(&box->refs);
    if (factory) {
        if (!remain) current_factory = NULL;
        ReleaseSRWLockExclusive(&factory_lock);
    }
    if (!remain) {
        if (!factory) pv_drop_elements(box->kind & (PvArray - 1), box->count, box->data);
        if (box->marshal != (IUnknown *)(uintptr_t)-1 && box->marshal) IUnknown_Release(box->marshal);
        HeapFree(GetProcessHeap(), 0, box);
        InterlockedDecrement(&live_objects);
    }
    return remain;
}
static HRESULT query(PvInstance *box, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_POINTER;
    if (same_iid(iid, &IID_IUnknown) || same_iid(iid, &inspectable_iid) || same_iid(iid, &IID_IAgileObject) ||
        same_iid(iid, box->kind == PvFactory ? &activation_iid : &property_iid))
        *out = &box->primary;
    else if (box->kind != PropertyType_Empty &&
             same_iid(iid, box->kind == PvFactory ? &pv_statics_iid : reference_iid(box->kind)))
        *out = &box->secondary;
    else if (same_iid(iid, &IID_IMarshal))
        return winrt_query_ftm((IUnknown *)&box->primary, &box->marshal, iid, out);
    else return E_NOINTERFACE;
    addref(box);
    return S_OK;
}
static HRESULT get_iids(PvInstance *box, ULONG *count, IID **out) {
    if (!count || !out) return E_POINTER;
    *count = 0;
    *out = NULL;
    ULONG n = box->kind == PropertyType_Empty ? 1 : 2;
    IID *ids = CoTaskMemAlloc(n * sizeof(IID));
    if (!ids) return E_OUTOFMEMORY;
    ids[0] = box->kind == PvFactory ? activation_iid : property_iid;
    if (n == 2) ids[1] = box->kind == PvFactory ? pv_statics_iid : *reference_iid(box->kind);
    *count = n;
    *out = ids;
    return S_OK;
}
static HRESULT class_name(PvInstance *box, HSTRING *out) {
    if (!out) return E_POINTER;
    const WCHAR *name = pv_class_name;
    if (box->kind > 0) name = box->kind >= PvArray ? info[box->kind - PvArray].array_name : info[box->kind].scalar_name;
    return WindowsCreateString(name, (UINT32)lstrlenW(name), out);
}

#define VIEW_METHODS(type, prefix) \
    static HRESULT WINAPI prefix##_query(type *p, REFIID iid, void **out) {return query(((PvView *)p)->owner, iid, out);} \
    static ULONG WINAPI prefix##_add(type *p) {return addref(((PvView *)p)->owner);} \
    static ULONG WINAPI prefix##_release(type *p) {return release(((PvView *)p)->owner);} \
    static HRESULT WINAPI prefix##_iids(type *p, ULONG *n, IID **out) {return get_iids(((PvView *)p)->owner, n, out);} \
    static HRESULT WINAPI prefix##_name(type *p, HSTRING *out) {return class_name(((PvView *)p)->owner, out);} \
    static HRESULT WINAPI prefix##_trust(type *p, TrustLevel *out) { \
        (void)p; if (!out) return E_POINTER; *out = BaseTrust; return S_OK; }
#define VIEW_SLOTS(prefix) prefix##_query, prefix##_add, prefix##_release, prefix##_iids, prefix##_name, prefix##_trust
VIEW_METHODS(PvValue, value)
VIEW_METHODS(PvStatics, statics)
VIEW_METHODS(IActivationFactory, activation)
VIEW_METHODS(PvView, reference)

static HRESULT copy_element(unsigned kind, const void *src, void *dst) {
    if (kind == PropertyType_String) return WindowsDuplicateString(*(HSTRING const *)src, (HSTRING *)dst);
    if (kind == PropertyType_Inspectable) {
        IInspectable *object = *(IInspectable *const *)src;
        if (object) IInspectable_AddRef(object);
        *(IInspectable **)dst = object;
    } else __builtin_memcpy(dst, src, info[kind].width);
    return S_OK;
}

/* 數值跨型別轉換沿用 Automation 的範圍與捨入處理。同型別與陣列的直接複製留在客體。 */
static const VARTYPE number_variant[] = {VT_EMPTY, VT_UI1, VT_I2, VT_UI2, VT_I4, VT_UI4, VT_I8, VT_UI8, VT_R4, VT_R8};
static HRESULT convert_element(unsigned from, const void *src, unsigned to, void *dst) {
    if (from == to) return copy_element(to, src, dst);
    if (numeric(to) && (numeric(from) || from == PropertyType_String)) {
        VARIANT input = {0}, output = {0};
        if (from == PropertyType_String) {
            UINT32 length;
            const WCHAR *text = WindowsGetStringRawBuffer(*(HSTRING const *)src, &length);
            V_VT(&input) = VT_BSTR;
            V_BSTR(&input) = SysAllocStringLen(text, length);
            if (!V_BSTR(&input)) return E_OUTOFMEMORY;
        } else {
            V_VT(&input) = number_variant[from];
            __builtin_memcpy(&V_UI1(&input), src, info[from].width);
        }
        HRESULT hr = VariantChangeTypeEx(&output, &input, LOCALE_INVARIANT, 0, number_variant[to]);
        if (V_VT(&input) == VT_BSTR) SysFreeString(V_BSTR(&input));
        if (SUCCEEDED(hr)) __builtin_memcpy(dst, &V_UI1(&output), info[to].width);
        return hr == DISP_E_TYPEMISMATCH ? TYPE_E_TYPEMISMATCH : hr;
    }
    if (from == PropertyType_Guid && to == PropertyType_String) {
        WCHAR text[39];
        if (StringFromGUID2(src, text, ARRAYSIZE(text)) != 39) return E_FAIL;
        for (unsigned i = 1; i <= 36; ++i) if (text[i] >= L'A' && text[i] <= L'F') text[i] += L'a' - L'A';
        return WindowsCreateString(text + 1, 36, dst);
    }
    if (from == PropertyType_String && to == PropertyType_Guid) {
        UINT32 length;
        const WCHAR *text = WindowsGetStringRawBuffer(*(HSTRING const *)src, &length);
        if (length != 36 && length != 38) return TYPE_E_TYPEMISMATCH;
        if (length == 38 && (text[0] != L'{' || text[37] != L'}')) return TYPE_E_TYPEMISMATCH;
        WCHAR guid[39];
        guid[0] = L'{'; guid[37] = L'}'; guid[38] = 0;
        __builtin_memcpy(guid + 1, text + (length == 38), 36 * sizeof(WCHAR));
        return CLSIDFromString(guid, dst) == S_OK ? S_OK : TYPE_E_TYPEMISMATCH;
    }
    return TYPE_E_TYPEMISMATCH;
}
static BOOL convertible(unsigned from, unsigned to) {
    return from == to || (numeric(to) && (numeric(from) || from == PropertyType_String)) ||
           (from == PropertyType_Guid && to == PropertyType_String) || (from == PropertyType_String && to == PropertyType_Guid);
}
static HRESULT copy_elements(unsigned from, const BYTE *src, unsigned to, BYTE *dst, UINT32 n) {
    if (!convertible(from, to)) return TYPE_E_TYPEMISMATCH;
    if (from == to && from != PropertyType_String && from != PropertyType_Inspectable) {
        if (n) __builtin_memcpy(dst, src, (size_t)n * info[to].width);
        return S_OK;
    }
    for (UINT32 i = 0; i < n; ++i) {
        HRESULT hr = convert_element(from, src + (size_t)i * info[from].width, to, dst + (size_t)i * info[to].width);
        if (FAILED(hr)) {pv_drop_elements(to, i, dst); return hr;}
    }
    return S_OK;
}
static HRESULT scalar_value(PvInstance *box, unsigned to, void *out) {
    if (!out) return E_POINTER;
    if (to == PropertyType_String) *(HSTRING *)out = NULL;
    if (box->kind >= PvArray || !box->kind) return TYPE_E_TYPEMISMATCH;
    return convert_element((unsigned)box->kind, box->data, to, out);
}
static HRESULT array_value(PvInstance *box, unsigned to, UINT32 *count, void **out) {
    if (!count || !out) return E_POINTER;
    *count = 0;
    *out = NULL;
    if (box->kind < PvArray || !convertible(box->kind - PvArray, to)) return TYPE_E_TYPEMISMATCH;
    size_t bytes;
    if (__builtin_mul_overflow((size_t)box->count, info[to].width, &bytes)) return E_OUTOFMEMORY;
    if (!bytes) return S_OK;
    BYTE *copy = CoTaskMemAlloc(bytes);
    if (!copy) return E_OUTOFMEMORY;
    HRESULT hr = copy_elements(box->kind - PvArray, box->data, to, copy, box->count);
    if (FAILED(hr)) {CoTaskMemFree(copy); return hr;}
    *count = box->count;
    *out = copy;
    return S_OK;
}
static HRESULT WINAPI get_type(PvValue *self, PvKind *out) {
    if (!out) return E_POINTER;
    *out = (PvKind)((PvView *)self)->owner->kind;
    return S_OK;
}
static HRESULT WINAPI is_numeric(PvValue *self, boolean *out) {
    if (!out) return E_POINTER;
    *out = numeric(((PvView *)self)->owner->kind);
    return S_OK;
}
static PvInstance *allocate_box(int kind, size_t bytes) {
    size_t total;
    if (__builtin_add_overflow(sizeof(PvInstance), bytes, &total)) return NULL;
    PvInstance *box = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
    if (!box) return NULL;
    box->refs = 1;
    box->kind = kind;
    box->marshal = (IUnknown *)(uintptr_t)-1;
    box->primary.owner = box->secondary.owner = box;
    if (kind == PvFactory) {
        box->primary.vtable = &activation_vtable;
        box->secondary.vtable = &statics_vtable;
    } else {
        box->primary.vtable = &value_vtable;
        box->secondary.vtable = kind >= PvArray ? array_reference_vtable : scalar_reference_vtable;
    }
    InterlockedIncrement(&live_objects);
    return box;
}
static HRESULT make_value(int kind, UINT32 count, const void *data, IInspectable **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (count && !data) return E_POINTER;
    unsigned base = kind & (PvArray - 1);
    size_t bytes;
    if (__builtin_mul_overflow((size_t)count, info[base].width, &bytes)) return E_OUTOFMEMORY;
    PvInstance *box = allocate_box(kind, bytes);
    if (!box) return E_OUTOFMEMORY;
    HRESULT hr = count ? copy_elements(base, data, base, box->data, count) : S_OK;
    if (FAILED(hr)) {release(box); return hr;}
    box->count = count;
    *out = (IInspectable *)&box->primary;
    return S_OK;
}
static HRESULT WINAPI make_empty(PvStatics *self, IInspectable **out) {
    (void)self;
    return make_value(PropertyType_Empty, 0, NULL, out);
}
static HRESULT WINAPI make_Inspectable(PvStatics *self, IInspectable *v, IInspectable **out) {
    (void)self;
    if (!out) return E_POINTER;
    if (v) IInspectable_AddRef(v);
    *out = v;
    return S_OK;
}
#define PV_OBJECT(tag, ctype, signature, name) \
    static HRESULT WINAPI get_##tag##_array(PvValue *self, UINT32 *n, ctype **out) { \
        return array_value(((PvView *)self)->owner, PropertyType_##tag, n, (void **)out); \
    } \
    static HRESULT WINAPI make_##tag##_array(PvStatics *self, UINT32 n, ctype *in, IInspectable **out) { \
        (void)self; return make_value(PropertyType_##tag##Array, n, in, out); \
    }
#define PV_TYPE(tag, ctype, signature, name) \
    PV_OBJECT(tag, ctype, signature, name) \
    static HRESULT WINAPI get_##tag(PvValue *self, ctype *out) { \
        return scalar_value(((PvView *)self)->owner, PropertyType_##tag, out); \
    } \
    static HRESULT WINAPI make_##tag(PvStatics *self, ctype in, IInspectable **out) { \
        (void)self; return make_value(PropertyType_##tag, 1, &in, out); \
    }
#include "winrt_property_types.inc"
#undef PV_TYPE
#undef PV_OBJECT

static const PvValueVtbl value_vtable = {
    VIEW_SLOTS(value), .get_Type = get_type, .get_IsNumericScalar = is_numeric,
#define PV_OBJECT(tag, ...) .Get##tag##Array = get_##tag##_array,
#define PV_TYPE(tag, ...) .Get##tag = get_##tag, PV_OBJECT(tag)
#include "winrt_property_types.inc"
#undef PV_TYPE
#undef PV_OBJECT
};
static const PvStaticsVtbl statics_vtable = {
    VIEW_SLOTS(statics), .CreateEmpty = make_empty,
#define PV_TYPE(tag, ...) .Create##tag = make_##tag, .Create##tag##Array = make_##tag##_array,
#define PV_OBJECT PV_TYPE
#include "winrt_property_types.inc"
#undef PV_OBJECT
#undef PV_TYPE
};
static HRESULT WINAPI reference_scalar(PvView *view, void *out) {
    return scalar_value(view->owner, view->owner->kind, out);
}
static HRESULT WINAPI reference_array(PvView *view, UINT32 *n, void **out) {
    return array_value(view->owner, view->owner->kind - PvArray, n, out);
}
static const void *const scalar_reference_vtable[] = {VIEW_SLOTS(reference), reference_scalar};
static const void *const array_reference_vtable[] = {VIEW_SLOTS(reference), reference_array};
static HRESULT WINAPI activate(IActivationFactory *self, IInspectable **out) {
    (void)self;
    if (!out) return E_POINTER;
    *out = NULL;
    return E_NOTIMPL; /* PropertyValue 僅提供靜態建立方法。 */
}
static const IActivationFactoryVtbl activation_vtable = {VIEW_SLOTS(activation), activate};

HRESULT WINAPI DllGetActivationFactory(HSTRING id, IActivationFactory **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    UINT32 length;
    const WCHAR *name = WindowsGetStringRawBuffer(id, &length);
    if (length != ARRAYSIZE(pv_class_name) - 1 || __builtin_memcmp(name, pv_class_name, length * sizeof(WCHAR)))
        return CLASS_E_CLASSNOTAVAILABLE;
    AcquireSRWLockExclusive(&factory_lock);
    if (current_factory) addref(current_factory);
    else current_factory = allocate_box(PvFactory, 0);
    if (current_factory) *out = (IActivationFactory *)&current_factory->primary;
    ReleaseSRWLockExclusive(&factory_lock);
    return *out ? S_OK : E_OUTOFMEMORY;
}
HRESULT WINAPI DllCanUnloadNow(void) {return InterlockedCompareExchange(&live_objects, 0, 0) ? S_FALSE : S_OK;}

#include "guest_winrt_typename.inc"
#include "guest_winrt_signature.inc"
