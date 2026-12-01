/* C++/CX 物件投影先詢問物件實作的介面，再使用 WinRT 純量或 COM 身分。 */
#include <stdio.h>

static const GUID cx_stringable = {0x96369f54,0x8eb6,0x48f0,{0xab,0xce,0xc1,0xb2,0x11,0xe6,0x27,0xc3}};
typedef union {
    BYTE data[16];
    GUID guid;
    HSTRING string;
    float single;
    double real;
} CxValueData;

typedef struct {
    unsigned width;
    uint32_t (*hash)(const CxValueData *);
    HSTRING (*string)(const CxValueData *);
} CxValueOps;

#define VCCORLIB_SCALAR(tag,type,owner,abi,hash,slot) \
    static uint32_t cx_value_hash_##tag(const CxValueData *data) { \
        type value; __builtin_memcpy(&value, data, sizeof(value)); return hash_##tag(&value); \
    } \
    static HSTRING cx_value_string_##tag(const CxValueData *data) { \
        type value; __builtin_memcpy(&value, data, sizeof(value)); return cx_string_##tag(&value); \
    }
#include "vccorlib_scalar_types.inc"
#undef VCCORLIB_SCALAR

static uint32_t cx_value_hash_guid(const CxValueData *data) { return data->guid.Data1; }
static HSTRING cx_value_string_guid(const CxValueData *data) { return cx_string_Guid(&data->guid); }
static uint32_t cx_value_hash_string(const CxValueData *data) {
    UINT32 length, hash = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(data->string, &length);
    for (UINT32 i = 0; i < length; ++i) hash += text[i];
    return hash;
}

/* IPropertyValue 在 Guid、DateTime、TimeSpan 的方法順序與 PropertyType 編號不同。 */
static const unsigned char cx_property_slot[] = {
    0,8,9,10,11,12,13,14,15,16,17,18,19,0,21,22,20,23,24,25
};
static const CxValueOps cx_value_ops[] = {
#define VCCORLIB_SCALAR(tag,type,owner,abi,hash,slot) [slot] = {sizeof(type), cx_value_hash_##tag, cx_value_string_##tag},
#include "vccorlib_scalar_types.inc"
#undef VCCORLIB_SCALAR
    [19] = {sizeof(HSTRING), cx_value_hash_string, NULL},
    [20] = {sizeof(GUID), cx_value_hash_guid, cx_value_string_guid},
    [21] = {8, NULL, NULL}, [22] = {8, NULL, NULL},
    [23] = {sizeof(Point), NULL, NULL}, [24] = {sizeof(Size), NULL, NULL}, [25] = {sizeof(Rect), NULL, NULL}
};

typedef struct { IUnknown *view; int kind; unsigned slot; } CxProperty;
static IUnknown *cx_view(IUnknown *object, REFIID iid) {
    IUnknown *view = NULL;
    if (object) IUnknown_QueryInterface(object, iid, (void **)&view);
    return view;
}

static HRESULT cx_property_type(CxProperty *property) {
    if (!property->view) return S_FALSE;
    void **methods = *(void ***)property->view;
    HRESULT hr = ((HRESULT (WINAPI *)(IUnknown *, int *))methods[6])(property->view, &property->kind);
    if (SUCCEEDED(hr) && (unsigned)property->kind < ARRAYSIZE(cx_property_slot))
        property->slot = cx_property_slot[property->kind];
    return hr;
}
static HRESULT cx_property_open(IUnknown *object, CxProperty *property) {
    property->view = cx_view(object, (const GUID *)&iid_property_value);
    return cx_property_type(property);
}

static HRESULT cx_property_get(const CxProperty *property, CxValueData *out) {
    void **methods = *(void ***)property->view;
    return ((HRESULT (WINAPI *)(IUnknown *, void *))methods[property->slot])(property->view, out);
}
static void cx_property_release(const CxProperty *property) {
    if (property->view) IUnknown_Release(property->view);
}
static void cx_value_clear(const CxProperty *property, CxValueData *value) {
    if (property->kind == 12) WindowsDeleteString(value->string);
}

unsigned char cx_object_reference(IUnknown *a, IUnknown *b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    IUnknown *ida = cx_view(a, &cx_unknown), *idb = cx_view(b, &cx_unknown);
    unsigned char same = ida && ida == idb;
    if (ida) IUnknown_Release(ida);
    if (idb) IUnknown_Release(idb);
    return same;
}

unsigned char cx_string_reference(HSTRING a, HSTRING b) {
    int comparison = 0;
    cx_check(WindowsCompareStringOrdinal(a, b, &comparison));
    return comparison == 0;
}
void cx_string_dispose(HSTRING value) { WindowsDeleteString(value); }

unsigned char cx_object_equals(IUnknown *self, IUnknown *other) {
    if (!self) cx_raise(E_POINTER);
    IUnknown *equatable = cx_view(self, &cx_equatable);
    unsigned char equal = 0;
    if (equatable) {
        void **methods = *(void ***)equatable;
        HRESULT hr = ((HRESULT (WINAPI *)(IUnknown *, IUnknown *, unsigned char *))methods[6])(equatable, other, &equal);
        IUnknown_Release(equatable);
        cx_check(hr);
        return equal;
    }
    if (!other) return 0;
    CxProperty a = {0}, b = {0};
    CxValueData av = {0}, bv = {0};
    HRESULT hr = S_OK;
    a.view = cx_view(self, (const GUID *)&iid_property_value);
    if (a.view) b.view = cx_view(other, (const GUID *)&iid_property_value);
    if (b.view) {
        hr = cx_property_type(&a);
        if (SUCCEEDED(hr)) hr = cx_property_type(&b);
        if (SUCCEEDED(hr) && a.kind == b.kind && a.slot) {
            hr = cx_property_get(&a, &av);
            if (SUCCEEDED(hr)) hr = cx_property_get(&b, &bv);
            if (SUCCEEDED(hr)) {
                if (a.kind == 8) equal = av.single == bv.single;
                else if (a.kind == 9) equal = av.real == bv.real;
                else equal = __builtin_memcmp(&av, &bv, cx_value_ops[a.slot].width) == 0;
            }
        }
    }
    cx_value_clear(&a, &av);
    cx_value_clear(&b, &bv);
    cx_property_release(&a);
    cx_property_release(&b);
    cx_check(hr);
    return equal || cx_object_reference(self, other);
}

int cx_object_hash(IUnknown *self) {
    if (!self) cx_raise(E_POINTER);
    IUnknown *equatable = cx_view(self, &cx_equatable);
    if (equatable) {
        int hash = 0;
        void **methods = *(void ***)equatable;
        HRESULT hr = ((HRESULT (WINAPI *)(IUnknown *, int *))methods[7])(equatable, &hash);
        IUnknown_Release(equatable);
        cx_check(hr);
        return hash;
    }
    CxProperty property = {0};
    CxValueData data = {0};
    HRESULT hr = cx_property_open(self, &property);
    if (SUCCEEDED(hr) && property.slot) hr = cx_property_get(&property, &data);
    cx_property_release(&property);
    if (FAILED(hr)) { cx_value_clear(&property, &data); cx_raise(hr); }
    if (property.slot && cx_value_ops[property.slot].hash) {
        int result = (int)cx_value_ops[property.slot].hash(&data);
        cx_value_clear(&property, &data);
        return result;
    }
    IUnknown *identity = cx_view(self, &cx_unknown);
    int result = (int)(uintptr_t)identity;
    if (identity) IUnknown_Release(identity);
    return result;
}

HSTRING WINAPI cx_abi_object_string(IUnknown *self, unsigned char use_printable) {
    if (!self) return NULL;
    HSTRING text = NULL;
    if (use_printable) {
        IUnknown *view = cx_view(self, &cx_stringable);
        if (!view) view = cx_view(self, &cx_printable);
        if (view) {
            HRESULT hr = ((HRESULT (WINAPI *)(IUnknown *, HSTRING *))(*(void ***)view)[6])(view, &text);
            IUnknown_Release(view);
            if (FAILED(hr)) { WindowsDeleteString(text); cx_raise(hr); }
            return text;
        }
    }
    CxProperty property = {0};
    CxValueData data = {0};
    HRESULT hr = cx_property_open(self, &property);
    if (SUCCEEDED(hr) && property.slot) hr = cx_property_get(&property, &data);
    cx_property_release(&property);
    if (FAILED(hr)) { cx_value_clear(&property, &data); cx_raise(hr); }
    if (property.slot) {
        if (property.kind == 12) return data.string;
        if (cx_value_ops[property.slot].string) return cx_value_ops[property.slot].string(&data);
    }
    IInspectable *view = (IInspectable *)cx_view(self, &cx_inspectable);
    if (view) {
        IInspectable_GetRuntimeClassName(view, &text);
        IInspectable_Release(view);
    }
    return text;
}
HSTRING cx_object_string(IUnknown *self) { return cx_abi_object_string(self, 1); }

unsigned char cx_delegate_equals(IUnknown *self, IUnknown *other) { return self == other; }
int cx_delegate_hash(IUnknown *self) { return (int)(uintptr_t)self; }
HSTRING cx_delegate_string(IUnknown *self) {
    (void)self;
    return cx_string_copy(L"Platform.Delegate", 17);
}

int __cdecl __stdio_common_vfprintf(unsigned long long, FILE *, const char *, _locale_t, va_list);
static void cx_console_printf(const char *format, ...) {
    va_list args;
    va_start(args, format);
    __stdio_common_vfprintf(0, stdout, format, NULL, args);
    va_end(args);
}
void cx_console_line(void) { cx_console_printf("\r\n"); }
void cx_console_string(HSTRING value) { cx_console_printf("%ls\r\n", WindowsGetStringRawBuffer(value, NULL)); }
void cx_console_object(IUnknown *object) {
    HSTRING text = cx_object_string(object);
    cx_console_string(text);
    WindowsDeleteString(text);
}
