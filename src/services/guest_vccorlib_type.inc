/* Platform.Type 的描述子可來自編譯器靜態資料，或由 XAML 名稱與 IInspectable 建立。 */
typedef struct { const WCHAR *name; int32_t code; } CxDescriptor;
typedef struct { HSTRING name; int32_t kind; } CxTypeName;
typedef struct {
    void **views[4];
    const CxDescriptor *descriptor;
    unsigned char owned;
    CxControl *control;
    IUnknown *marshal;
} CxType;
extern void **const cx_views_Type[4];
static SRWLOCK cx_descriptor_lock = SRWLOCK_INIT;
enum { CxPrimitiveKind, CxMetadataKind, CxCustomKind };
enum { CxEmptyCode = 0, CxObjectCode = 1, CxCustomCode = 24 };

/* 對應表同時描述 C++ 型別碼、WinRT PropertyType 及 XAML 短名稱。 */
typedef struct { CxDescriptor descriptor; const WCHAR *short_name; int property; } CxPrimitive;
enum {
#define CX_REFLECTED_TYPE(tag, code, property, short_name, full_name) CxPrimitive_##tag,
#include "vccorlib_reflected_types.inc"
#undef CX_REFLECTED_TYPE
};
static const CxPrimitive cx_primitives[] = {
#define CX_REFLECTED_TYPE(tag, code, property, short_name, full_name) {{full_name, code}, short_name, property},
#include "vccorlib_reflected_types.inc"
#undef CX_REFLECTED_TYPE
};

static int cx_same_name(const WCHAR *left, const WCHAR *right) {
    if (!left || !right) return left == right;
    while (*left && *left == *right) { ++left; ++right; }
    return *left == *right;
}

static HRESULT cx_copy_descriptor(const WCHAR *name, int code, CxDescriptor **out) {
    size_t length = name ? (size_t)lstrlenW(name) : 0;
    size_t bytes;
    if (__builtin_mul_overflow(length + 1, sizeof(WCHAR), &bytes) ||
        bytes > SIZE_MAX - sizeof(CxDescriptor)) return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    CxDescriptor *desc = cx_storage_try(sizeof(*desc) + bytes, 0, 0);
    if (!desc) return E_OUTOFMEMORY;
    WCHAR *text = (WCHAR *)(desc + 1);
    if (length) __builtin_memcpy(text, name, length * sizeof(*text));
    text[length] = 0;
    *desc = (CxDescriptor){text, code};
    *out = desc;
    return S_OK;
}

static HRESULT cx_descriptor_from_name(CxTypeName type, CxDescriptor **out) {
    const WCHAR *name = WindowsGetStringRawBuffer(type.name, NULL);
    int code = CxEmptyCode;
    switch (type.kind) {
    case CxPrimitiveKind:
        for (unsigned i = 0; i < ARRAYSIZE(cx_primitives); ++i) {
            if (cx_same_name(name, cx_primitives[i].short_name)) {
                code = cx_primitives[i].descriptor.code;
                name = cx_primitives[i].descriptor.name;
                break;
            }
        }
        break;
    case CxMetadataKind: code = CxObjectCode; break;
    case CxCustomKind: code = CxCustomCode; break;
    default: return E_FAIL;
    }
    return cx_copy_descriptor(name, code, out);
}

static HRESULT cx_descriptor_from_object(IInspectable *object, CxDescriptor **out) {
    if (!object) return E_POINTER;
    IInspectable *property = NULL;
    if (SUCCEEDED(IInspectable_QueryInterface(object, (const GUID *)&iid_property_value, (void **)&property))) {
        int kind;
        HRESULT hr = ((HRESULT (WINAPI *)(IInspectable *, int *))(*(void ***)property)[6])(property, &kind);
        IInspectable_Release(property);
        if (FAILED(hr)) return hr;
        for (unsigned i = 0; i < ARRAYSIZE(cx_primitives); ++i) {
            const CxPrimitive *p = cx_primitives + i;
            if (p->property == kind) return cx_copy_descriptor(p->descriptor.name, p->descriptor.code, out);
        }
    }
    HSTRING name = NULL;
    HRESULT hr = IInspectable_GetRuntimeClassName(object, &name);
    if (SUCCEEDED(hr)) hr = cx_copy_descriptor(WindowsGetStringRawBuffer(name, NULL), CxObjectCode, out);
    WindowsDeleteString(name);
    return hr;
}

static CxType *cx_type_initialize(CxType *self, const CxDescriptor *desc, int owned) {
    if (!self->control) {
        CxControl *control = cx_storage_try(sizeof(*control), 0, 0);
        if (!control) {
            if (owned) cx_storage_free((void *)desc);
            cx_raise(E_OUTOFMEMORY);
        }
        cx_control_init(control, (IUnknown *)self, 0, 0, 0);
        self->control = control;
        cx_track_control(control);
    }
    self->descriptor = desc;
    self->owned = (unsigned char)owned;
    self->marshal = (IUnknown *)(uintptr_t)-1;
    for (unsigned i = 1; i < ARRAYSIZE(self->views); ++i) self->views[i] = cx_views_Type[i];
    InterlockedExchangePointer((void *volatile *)&self->views[0], cx_views_Type[0]);
    return self;
}

static CxType *cx_new_type(const CxDescriptor *desc, int owned) {
    CxType *type = cx_try_allocate_object(offsetof(CxType, control), sizeof(CxType), 0, 0);
    if (!type) {
        if (owned) cx_storage_free((void *)desc);
        cx_raise(E_OUTOFMEMORY);
    }
    return cx_type_initialize(type, desc, owned);
}

CxType *WINAPI cx_make_type_id(const CxDescriptor *desc) { return cx_new_type(desc, 0); }
CxType *cx_type_ctor_descriptor(CxType *self, const CxDescriptor *desc) {
    return cx_type_initialize(self, desc, 0);
}

CxType *cx_type_ctor_name(CxType *self, CxTypeName input) {
    CxDescriptor *desc = NULL;
    HRESULT hr = cx_descriptor_from_name(input, &desc);
    WindowsDeleteString(input.name);
    cx_check(hr);
    return cx_type_initialize(self, desc, 1);
}

CxType *cx_type_ctor_object(CxType *self, IInspectable *input) {
    CxDescriptor *desc = NULL;
    cx_check(cx_descriptor_from_object(input, &desc));
    return cx_type_initialize(self, desc, 1);
}

CxType *cx_reflect_object(IInspectable *object) {
    CxDescriptor *desc = NULL;
    cx_check(cx_descriptor_from_object(object, &desc));
    return cx_new_type(desc, 1);
}

CxType *cx_type_from_name(CxTypeName input) {
    CxDescriptor *desc = NULL;
    HRESULT hr = cx_descriptor_from_name(input, &desc);
    WindowsDeleteString(input.name);
    cx_check(hr);
    return cx_new_type(desc, 1);
}

#define CX_REFLECT(tag) \
    CxType *cx_reflect_##tag(const void *value) { \
        (void)value; return cx_new_type(&cx_primitives[CxPrimitive_##tag].descriptor, 0); \
    }
#define VCCORLIB_SCALAR(tag, type, owner, abi, hash, slot) CX_REFLECT(tag)
#include "vccorlib_scalar_types.inc"
#undef VCCORLIB_SCALAR
CX_REFLECT(Guid)
#undef CX_REFLECT

static HRESULT cx_type_read(CxType *self, HSTRING *text, int *code, int project_name) {
    if (!self) return E_POINTER;
    HRESULT hr = (HRESULT)0x80000013L; /* RO_E_CLOSED */
    if (self->owned) AcquireSRWLockShared(&cx_descriptor_lock);
    const CxDescriptor *desc = self->descriptor;
    if (desc) {
        hr = S_OK;
        if (code) *code = desc->code;
        if (text) {
            const WCHAR *name = desc->name;
            if (project_name) for (unsigned i = 0; i < ARRAYSIZE(cx_primitives); ++i) {
                if (cx_same_name(name, cx_primitives[i].descriptor.name)) {
                    name = cx_primitives[i].short_name;
                    break;
                }
            }
            hr = WindowsCreateString(name, name ? (UINT32)lstrlenW(name) : 0, text);
        }
    }
    if (self->owned) ReleaseSRWLockShared(&cx_descriptor_lock);
    return hr;
}

HSTRING cx_type_full_name(CxType *self) {
    HSTRING text = NULL;
    cx_check(cx_type_read(self, &text, NULL, 0));
    return text;
}

int cx_type_code(CxType *self) {
    int code;
    cx_check(cx_type_read(self, NULL, &code, 0));
    return code;
}

CxTypeName *cx_type_to_name(CxTypeName *out, CxType *self) {
    int code;
    HSTRING text = NULL;
    cx_check(cx_type_read(self, &text, &code, 1));
    int kind = CxPrimitiveKind;
    switch (code) {
    case CxEmptyCode: case CxObjectCode: case 16: case 19: case 20: case 21: case 22:
        kind = CxMetadataKind; break;
    case CxCustomCode: kind = CxCustomKind; break;
    }
    *out = (CxTypeName){text, kind};
    return out;
}

void cx_type_dispose(CxType *self) {
    if (!self->owned) return;
    AcquireSRWLockExclusive(&cx_descriptor_lock);
    const CxDescriptor *desc = self->descriptor;
    self->descriptor = NULL;
    ReleaseSRWLockExclusive(&cx_descriptor_lock);
    if (desc) cx_storage_free((void *)desc);
}

int cx_type_hash(CxType *self) {
    if (self->owned) AcquireSRWLockShared(&cx_descriptor_lock);
    int hash = (int)(uintptr_t)self->descriptor;
    if (self->owned) ReleaseSRWLockShared(&cx_descriptor_lock);
    return hash;
}

unsigned char cx_type_equals(CxType *self, IUnknown *other) {
    IUnknown *identity = NULL;
    if (other) IUnknown_QueryInterface(other, &cx_unknown, (void **)&identity);
    CxType *type = identity && *(void ***)identity == cx_views_Type[0] ? (CxType *)identity : NULL;
    AcquireSRWLockShared(&cx_descriptor_lock);
    unsigned char equal = self == type || (self && type && self->descriptor && self->descriptor == type->descriptor);
    ReleaseSRWLockShared(&cx_descriptor_lock);
    if (identity) IUnknown_Release(identity);
    return equal;
}

HRESULT WINAPI cx_ty_qi(void *view, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    CxType *type = cx_complete(view);
    unsigned index;
    if (cx_guid_is(iid, &cx_unknown) || cx_guid_is(iid, &cx_inspectable) || cx_guid_is(iid, &cx_agile)) index = 0;
    else if (cx_guid_is(iid, &cx_closable)) index = 1;
    else if (cx_guid_is(iid, &cx_equatable)) index = 2;
    else if (cx_guid_is(iid, &cx_printable)) index = 3;
    else if (cx_guid_is(iid, &cx_marshal)) return winrt_query_ftm((IUnknown *)type, &type->marshal, iid, out);
    else return E_NOINTERFACE;
    *out = type->views + index;
    InterlockedIncrement(&type->control->strong);
    return S_OK;
}

ULONG WINAPI cx_ty_addref(void *view) {
    CxType *type = cx_complete(view);
    return InterlockedIncrement(&type->control->strong);
}

ULONG WINAPI cx_ty_release(void *view) {
    CxType *type = cx_complete(view);
    CxControl *control = type->control;
    ULONG count = InterlockedDecrement(&control->strong);
    if (!count) {
        InterlockedExchange(&control->strong, (LONG)0xc0000000U);
        cx_type_dispose(type);
        if (type->marshal && type->marshal != (IUnknown *)(uintptr_t)-1) IUnknown_Release(type->marshal);
        cx_control_release_target(control);
        cx_control_release(control);
    }
    return count;
}

HRESULT WINAPI cx_ty_iids(void *view, ULONG *count, GUID **out) {
    (void)view;
    const GUID ids[] = {cx_closable, cx_equatable, cx_printable};
    return cx_get_iids(ARRAYSIZE(ids), count, ids, out);
}
HRESULT WINAPI cx_ty_class(void *view, HSTRING *out) {
    (void)view;
    return out ? WindowsCreateString(L"Platform.Type", 13, out) : E_POINTER;
}
HRESULT WINAPI cx_ty_trust(void *view, int *level) { return cx_ex_trust(view, level); }
HRESULT WINAPI cx_ty_print(void *view, HSTRING *out) {
    if (!out) return E_POINTER;
    *out = NULL;
    return cx_type_read(cx_complete(view), out, NULL, 0);
}
HRESULT WINAPI cx_ty_equal(void *view, IUnknown *other, unsigned char *out) {
    if (!out) return E_POINTER;
    *out = cx_type_equals(cx_complete(view), other);
    return S_OK;
}
HRESULT WINAPI cx_ty_hash(void *view, int *out) {
    if (!out) return E_POINTER;
    *out = cx_type_hash(cx_complete(view));
    return S_OK;
}
HRESULT WINAPI cx_ty_close(void *view) { cx_type_dispose(cx_complete(view)); return S_OK; }
