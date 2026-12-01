/* 編譯器在自訂裝箱物件的 IInspectable 後放置 IPropertyValue。
   引用、身分及型別列舉均由擁有者管理，系統值由目前公寓的工廠建立。 */
#include "winrt_property_abi.h"

static HRESULT cx_get_property_statics(PvStatics **out) {
    return cx_activation_name(pv_class_name, &pv_statics_iid, (void **)out);
}
IInspectable *WINAPI cx_create_value(int code, const void *data) {
    int kind = 0;
    for (unsigned i = 0; i < ARRAYSIZE(cx_primitives); ++i)
        if (cx_primitives[i].descriptor.code == code) {kind = cx_primitives[i].property; break;}
    if (kind <= 0 || kind == PropertyType_Inspectable) return NULL;
    if (!data) cx_raise(E_POINTER);
    PvStatics *factory = NULL;
    cx_check(cx_get_property_statics(&factory));
    IInspectable *object = NULL;
    HRESULT hr;
    switch (kind) {
#define PV_OBJECT(...)
#define PV_TYPE(tag, ctype, ...) case PropertyType_##tag: { \
        ctype value; __builtin_memcpy(&value, data, sizeof(value)); \
        hr = factory->lpVtbl->Create##tag(factory, value, &object); break; }
#include "winrt_property_types.inc"
#undef PV_TYPE
#undef PV_OBJECT
    default: hr = E_INVALIDARG; break;
    }
    factory->lpVtbl->Release(factory);
    cx_check(hr);
    return object;
}
IInspectable *WINAPI cx_box_string(HSTRING value) {
    return value ? cx_create_value(cx_primitives[CxPrimitive_String].descriptor.code, &value) : NULL;
}
typedef HRESULT (WINAPI *CxReadBox)(IInspectable *, HSTRING *);
typedef HRESULT (WINAPI *CxReadBoxArray)(IInspectable *, UINT32 *, void **);
HSTRING WINAPI cx_unbox_string(unsigned char dynamic, IInspectable *object) {
    if (!object) return NULL;
    IInspectable *reference = NULL;
    HRESULT hr = IInspectable_QueryInterface(object, &pv_scalar_iid[PropertyType_String], (void **)&reference);
    if (dynamic && FAILED(hr)) return NULL;
    cx_check(hr);
    HSTRING value = NULL;
    hr = ((CxReadBox)(*(void ***)reference)[6])(reference, &value);
    IInspectable_Release(reference);
    cx_check(hr);
    return value;
}

static IInspectable *cx_box_owner(PvValue *self) {return (IInspectable *)((void **)self - 1);}
static HRESULT WINAPI cx_box_query(PvValue *s, REFIID id, void **out) {return IInspectable_QueryInterface(cx_box_owner(s), id, out);}
static ULONG WINAPI cx_box_add(PvValue *s) {return IInspectable_AddRef(cx_box_owner(s));}
static ULONG WINAPI cx_box_release(PvValue *s) {return IInspectable_Release(cx_box_owner(s));}
static HRESULT WINAPI cx_box_iids(PvValue *s, ULONG *n, IID **ids) {return IInspectable_GetIids(cx_box_owner(s), n, ids);}
static HRESULT WINAPI cx_box_name(PvValue *s, HSTRING *out) {return IInspectable_GetRuntimeClassName(cx_box_owner(s), out);}
static HRESULT WINAPI cx_box_trust(PvValue *s, TrustLevel *out) {return IInspectable_GetTrustLevel(cx_box_owner(s), out);}

/* 自訂陣列可同時列出多個介面。依其 GetIids 順序選擇第一個已知的 IReferenceArray<T>，
   交由同一系統工廠執行型別轉換，並釋放客體擁有者傳回的元素及緩衝。 */
static HRESULT cx_system_array(PvValue *self, PvValue **out) {
    *out = NULL;
    IInspectable *owner = cx_box_owner(self);
    ULONG count = 0;
    IID *ids = NULL;
    HRESULT hr = IInspectable_GetIids(owner, &count, &ids);
    if (FAILED(hr)) return hr;
    unsigned kind = 0;
    for (ULONG i = 0; i < count && !kind; ++i)
        for (unsigned k = 1; k < ARRAYSIZE(pv_array_iid); ++k)
            if (cx_guid_is(ids + i, &pv_array_iid[k])) {kind = k; break;}
    CoTaskMemFree(ids);
    if (!kind) return E_NOINTERFACE;
    IInspectable *reference = NULL;
    hr = IInspectable_QueryInterface(owner, &pv_array_iid[kind], (void **)&reference);
    if (FAILED(hr)) return hr;
    UINT32 n = 0;
    void *elements = NULL;
    hr = ((CxReadBoxArray)(*(void ***)reference)[6])(reference, &n, &elements);
    IInspectable_Release(reference);
    if (FAILED(hr)) return hr;
    if (n && !elements) return E_POINTER;
    PvStatics *factory = NULL;
    hr = cx_get_property_statics(&factory);
    IInspectable *box = NULL;
    if (SUCCEEDED(hr)) {
        switch (kind) {
#define PV_TYPE(tag, ...) case PropertyType_##tag: hr = factory->lpVtbl->Create##tag##Array(factory, n, elements, &box); break;
#define PV_OBJECT PV_TYPE
#include "winrt_property_types.inc"
#undef PV_OBJECT
#undef PV_TYPE
        default: hr = E_NOINTERFACE; break;
        }
        factory->lpVtbl->Release(factory);
    }
    pv_drop_elements(kind, n, elements);
    CoTaskMemFree(elements);
    if (SUCCEEDED(hr)) {
        if (!box) return E_NOINTERFACE;
        hr = IInspectable_QueryInterface(box, (const IID *)&iid_property_value, (void **)out);
        IInspectable_Release(box);
    }
    return hr;
}
static HRESULT WINAPI cx_custom_type(PvValue *s, PvKind *out) {
    (void)s;
    if (!out) return E_POINTER;
    *out = PropertyType_OtherType;
    return S_OK;
}
static HRESULT WINAPI cx_custom_numeric(PvValue *s, boolean *out) {
    (void)s;
    if (!out) return E_POINTER;
    *out = 0;
    return S_OK;
}
static HRESULT WINAPI cx_array_type(PvValue *s, PvKind *out) {
    if (!out) return E_POINTER;
    PvValue *box = NULL;
    HRESULT hr = cx_system_array(s, &box);
    if (hr == E_NOINTERFACE) {*out = PropertyType_OtherTypeArray; return S_OK;}
    if (SUCCEEDED(hr)) {hr = box->lpVtbl->get_Type(box, out); box->lpVtbl->Release(box);}
    return hr;
}
static HRESULT WINAPI cx_array_numeric(PvValue *s, boolean *out) {
    if (!out) return E_POINTER;
    PvValue *box = NULL;
    HRESULT hr = cx_system_array(s, &box);
    if (hr == E_NOINTERFACE) {*out = 0; return S_OK;}
    if (SUCCEEDED(hr)) {hr = box->lpVtbl->get_IsNumericScalar(box, out); box->lpVtbl->Release(box);}
    return hr;
}
static HRESULT cx_custom_no_value(void) {
    RoOriginateError(E_NOTIMPL, NULL);
    return E_NOTIMPL;
}
#define PV_OBJECT(tag, ctype, ...) \
    static HRESULT WINAPI cx_custom_##tag##_array(PvValue *s, UINT32 *n, ctype **v) { \
        (void)s; (void)n; if (!v) return E_POINTER; *v = NULL; return cx_custom_no_value(); \
    } \
    static HRESULT WINAPI cx_array_##tag(PvValue *s, UINT32 *n, ctype **v) { \
        PvValue *box = NULL; HRESULT hr = cx_system_array(s, &box); \
        if (hr == E_NOINTERFACE) { \
            if (PropertyType_##tag != PropertyType_UInt8) RoTransformError(hr, E_NOTIMPL, NULL); \
            return E_NOTIMPL; \
        } \
        if (SUCCEEDED(hr)) {hr = box->lpVtbl->Get##tag##Array(box, n, v); box->lpVtbl->Release(box);} \
        return hr; \
    }
#define PV_TYPE(tag, ctype, ...) \
    PV_OBJECT(tag, ctype) \
    static HRESULT WINAPI cx_custom_##tag(PvValue *s, ctype *v) { \
        (void)s; (void)v; return cx_custom_no_value(); \
    }
#include "winrt_property_types.inc"
#undef PV_TYPE
#undef PV_OBJECT

#define CX_BOX_SLOTS cx_box_query, cx_box_add, cx_box_release, cx_box_iids, cx_box_name, cx_box_trust
static const PvValueVtbl cx_custom_table = {
    CX_BOX_SLOTS, .get_Type = cx_custom_type, .get_IsNumericScalar = cx_custom_numeric,
#define PV_OBJECT(tag, ...) .Get##tag##Array = cx_custom_##tag##_array,
#define PV_TYPE(tag, ...) .Get##tag = cx_custom_##tag, PV_OBJECT(tag)
#include "winrt_property_types.inc"
#undef PV_TYPE
#undef PV_OBJECT
};
static const PvValueVtbl cx_array_table = {
    CX_BOX_SLOTS, .get_Type = cx_array_type, .get_IsNumericScalar = cx_array_numeric,
#define PV_OBJECT(tag, ...) .Get##tag##Array = cx_array_##tag,
#define PV_TYPE(tag, ...) .Get##tag = cx_custom_##tag, PV_OBJECT(tag)
#include "winrt_property_types.inc"
#undef PV_TYPE
#undef PV_OBJECT
};
const PvValueVtbl *WINAPI cx_box_vtable(void *owner) {(void)owner; return &cx_custom_table;}
const PvValueVtbl *WINAPI cx_box_array_vtable(void *owner) {(void)owner; return &cx_array_table;}
