/* 從客體提供的 IRoMetaDataLocator 展開 WinRT 型別，依 UTF-8 簽章產生 UUID v5。
   解析一般巢狀引數使用顯式堆疊；只有 metadata 提供的欄位與預設介面才重入 locator。 */
#include <bcrypt.h>

typedef struct RoBuilder RoBuilder;
typedef struct RoLocator RoLocator;
typedef const WCHAR *const *RoNames;
typedef struct {
    HRESULT (WINAPI *locate)(const RoLocator *, const WCHAR *, RoBuilder *);
} RoLocatorVtbl;
struct RoLocator { const RoLocatorVtbl *vt; };
typedef struct {
    HRESULT (WINAPI *interface_id)(RoBuilder *, GUID);
    HRESULT (WINAPI *delegate_id)(RoBuilder *, GUID);
    HRESULT (WINAPI *group)(RoBuilder *, const WCHAR *, const WCHAR *, const GUID *);
    HRESULT (WINAPI *group_param)(RoBuilder *, const WCHAR *, UINT32, RoNames);
    HRESULT (WINAPI *runtime_class)(RoBuilder *, const WCHAR *, const WCHAR *, const GUID *);
    HRESULT (WINAPI *class_param)(RoBuilder *, const WCHAR *, UINT32, RoNames);
    HRESULT (WINAPI *structure)(RoBuilder *, const WCHAR *, UINT32, RoNames);
    HRESULT (WINAPI *enumeration)(RoBuilder *, const WCHAR *, const WCHAR *);
    HRESULT (WINAPI *parameterized_interface)(RoBuilder *, GUID, UINT32);
    HRESULT (WINAPI *parameterized_delegate)(RoBuilder *, GUID, UINT32);
} RoBuilderVtbl;
typedef struct {
    const RoLocator *locator;
    char *data;
    UINT32 size, capacity;
    HRESULT status;
} RoSignature;
struct RoBuilder {
    const RoBuilderVtbl *vt;
    RoSignature *signature;
    const RoBuilder *parent;
    const WCHAR *name;
    BOOL defined;
    UINT32 arity;
};

static HRESULT ro_fail(RoSignature *s, HRESULT status) {
    if (SUCCEEDED(s->status)) s->status = status;
    return s->status;
}
static BOOL ro_reserve(RoSignature *s, UINT32 additional) {
    if (FAILED(s->status)) return FALSE;
    UINT32 required;
    if (__builtin_add_overflow(s->size, additional, &required)) {ro_fail(s, E_OUTOFMEMORY); return FALSE;}
    if (required <= s->capacity) return TRUE;
    UINT32 capacity = s->capacity <= UINT32_MAX / 2 ? s->capacity * 2 : UINT32_MAX;
    if (capacity < 64) capacity = 64;
    if (capacity < required) capacity = required;
    char *data = s->data ? HeapReAlloc(GetProcessHeap(), 0, s->data, capacity) : HeapAlloc(GetProcessHeap(), 0, capacity);
    if (!data) {ro_fail(s, E_OUTOFMEMORY); return FALSE;}
    s->data = data;
    s->capacity = capacity;
    return TRUE;
}
static void ro_bytes(RoSignature *s, const void *data, UINT32 size) {
    if (!ro_reserve(s, size)) return;
    __builtin_memcpy(s->data + s->size, data, size);
    s->size += size;
}
static void ro_text(RoSignature *s, const char *text) {
    ro_bytes(s, text, (UINT32)__builtin_strlen(text));
}
static BOOL ro_same_name(const WCHAR *a, const WCHAR *b) {
    while (*a && *a == *b) {++a; ++b;}
    return *a == *b;
}
static void ro_name(RoSignature *s, const WCHAR *name) {
    if (!name || !*name) {ro_fail(s, E_INVALIDARG); return;}
    int length = lstrlenW(name);
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, length, NULL, 0, NULL, NULL);
    if (!bytes) {ro_fail(s, E_INVALIDARG); return;}
    if (!ro_reserve(s, (UINT32)bytes)) return;
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, length, s->data + s->size, bytes, NULL, NULL))
        ro_fail(s, E_INVALIDARG);
    else s->size += (UINT32)bytes;
}
static void ro_guid(RoSignature *s, const GUID *id) {
    static const unsigned char order[] = {3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    static const char hex[] = "0123456789abcdef";
    char encoded[38];
    unsigned used = 0;
    encoded[used++] = '{';
    for (unsigned i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) encoded[used++] = '-';
        BYTE b = ((const BYTE *)id)[order[i]];
        encoded[used++] = hex[b >> 4]; encoded[used++] = hex[b & 15];
    }
    encoded[used++] = '}';
    ro_bytes(s, encoded, used);
}
static const char *ro_fundamental(const WCHAR *name) {
#define PV_TYPE(tag, type, sig, n) if (PropertyType_##tag <= PropertyType_Inspectable || PropertyType_##tag == PropertyType_Guid) { \
        if (ro_same_name(name, L##n)) return sig; }
#define PV_OBJECT PV_TYPE
#include "winrt_property_types.inc"
#undef PV_TYPE
#undef PV_OBJECT
    return NULL;
}
static HRESULT ro_sequence(RoSignature *, const RoBuilder *, UINT32, RoNames, BOOL);
static BOOL ro_define(RoBuilder *b) {
    if (b->defined) {ro_fail(b->signature, E_INVALIDARG); return FALSE;}
    b->defined = TRUE;
    return SUCCEEDED(b->signature->status);
}
static HRESULT WINAPI ro_interface(RoBuilder *b, GUID id) {
    if (ro_define(b)) ro_guid(b->signature, &id);
    return b->signature->status;
}
static HRESULT WINAPI ro_delegate(RoBuilder *b, GUID id) {
    if (ro_define(b)) {
        ro_text(b->signature, "delegate("); ro_guid(b->signature, &id); ro_text(b->signature, ")");
    }
    return b->signature->status;
}
static HRESULT WINAPI ro_param(RoBuilder *b, GUID id, UINT32 arity) {
    if (!ro_define(b)) return b->signature->status;
    if (!arity) return ro_fail(b->signature, E_INVALIDARG);
    ro_text(b->signature, "pinterface("); ro_guid(b->signature, &id);
    b->arity = arity;
    return b->signature->status;
}
static HRESULT ro_named_default(RoBuilder *b, const char *prefix, const WCHAR *name, const GUID *known,
                                UINT32 count, RoNames elements, BOOL parameterized) {
    RoSignature *s = b->signature;
    if (!ro_define(b)) return s->status;
    ro_text(s, prefix); ro_name(s, name); ro_text(s, ";");
    if (known) ro_guid(s, known);
    else ro_sequence(s, b, count, elements, parameterized);
    ro_text(s, ")");
    return s->status;
}
#define RO_DEFAULT_FUNCS(tag, prefix) \
    static HRESULT WINAPI ro_##tag(RoBuilder *b, const WCHAR *name, const WCHAR *type, const GUID *id) { \
        return ro_named_default(b, prefix, name, id, 1, &type, FALSE); \
    } \
    static HRESULT WINAPI ro_##tag##_param(RoBuilder *b, const WCHAR *name, UINT32 count, RoNames elements) { \
        return ro_named_default(b, prefix, name, NULL, count, elements, TRUE); \
    }
RO_DEFAULT_FUNCS(group, "ig(")
RO_DEFAULT_FUNCS(runtime, "rc(")
static HRESULT WINAPI ro_struct(RoBuilder *b, const WCHAR *name, UINT32 n, RoNames fields) {
    RoSignature *s = b->signature;
    if (!ro_define(b)) return s->status;
    if (!n || !fields) return ro_fail(s, E_INVALIDARG);
    ro_text(s, "struct("); ro_name(s, name);
    for (UINT32 i = 0; i < n && SUCCEEDED(s->status); ++i) {
        ro_text(s, ";"); ro_sequence(s, b, 1, fields + i, FALSE);
    }
    ro_text(s, ")");
    return s->status;
}
static HRESULT WINAPI ro_enum(RoBuilder *b, const WCHAR *name, const WCHAR *base) {
    RoSignature *s = b->signature;
    if (!ro_define(b)) return s->status;
    if (!base || (!ro_same_name(base, L"Int32") && !ro_same_name(base, L"UInt32"))) return ro_fail(s, E_INVALIDARG);
    ro_text(s, "enum("); ro_name(s, name); ro_text(s, ";"); ro_text(s, ro_fundamental(base)); ro_text(s, ")");
    return s->status;
}
static const RoBuilderVtbl ro_builder_vtable = {ro_interface, ro_delegate, ro_group, ro_group_param,
    ro_runtime, ro_runtime_param, ro_struct, ro_enum, ro_param, ro_param};
static HRESULT ro_sequence(RoSignature *s, const RoBuilder *parent, UINT32 count, RoNames names, BOOL param_root) {
    if (FAILED(s->status)) return s->status;
    size_t bytes;
    if (!count || !names) return ro_fail(s, E_INVALIDARG);
    if (__builtin_mul_overflow((size_t)count, sizeof(UINT32), &bytes)) return ro_fail(s, E_OUTOFMEMORY);
    UINT32 local[16];
    UINT32 *remaining = count <= ARRAYSIZE(local) ? local : HeapAlloc(GetProcessHeap(), 0, bytes);
    if (!remaining) return ro_fail(s, E_OUTOFMEMORY);
    UINT32 depth = 0;
    for (UINT32 i = 0; i < count; ++i) {
        const WCHAR *name = names[i];
        if (!name || !*name || (i && !depth)) {ro_fail(s, E_INVALIDARG); break;}
        if (depth) ro_text(s, ";");
        UINT32 arity = 0;
        const char *basic = ro_fundamental(name);
        if (basic) ro_text(s, basic);
        else {
            for (const RoBuilder *p = parent; p; p = p->parent)
                if (ro_same_name(p->name, name)) {ro_fail(s, E_INVALIDARG); break;}
            if (FAILED(s->status)) break;
            RoBuilder builder = {&ro_builder_vtable, s, parent, name, FALSE, 0};
            HRESULT hr = s->locator->vt->locate(s->locator, name, &builder);
            if (FAILED(hr)) ro_fail(s, hr);
            else if (!builder.defined) ro_fail(s, E_INVALIDARG);
            arity = builder.arity;
        }
        if (FAILED(s->status)) break;
        if ((!i && param_root && !arity) || arity > count - i - 1) {ro_fail(s, E_INVALIDARG); break;}
        if (depth) --remaining[depth - 1];
        if (arity) remaining[depth++] = arity;
        while (depth && !remaining[depth - 1]) {--depth; ro_text(s, ")");}
    }
    if (depth) ro_fail(s, E_INVALIDARG);
    if (remaining != local) HeapFree(GetProcessHeap(), 0, remaining);
    return s->status;
}
HRESULT WINAPI RoGetParameterizedTypeInstanceIID(UINT32 n, RoNames names, const RoLocator *locator, GUID *iid, void **extra) {
    if (extra) *extra = NULL;
    if (!iid) return E_INVALIDARG;
    *iid = (GUID){0};
    if (!locator || !names || n < 2) return E_INVALIDARG;
    static const BYTE namespace_id[] = {0x11,0xf4,0x7a,0xd5,0x7b,0x73,0x42,0xc0,0xab,0xae,0x87,0x8b,0x1e,0x16,0xad,0xee};
    RoSignature s = {.locator = locator};
    ro_bytes(&s, namespace_id, sizeof(namespace_id));
    ro_sequence(&s, NULL, n, names, TRUE);
    if (ro_reserve(&s, 1)) {
        s.data[s.size] = 0;
        BYTE digest[20];
        BCRYPT_ALG_HANDLE provider = NULL;
        NTSTATUS status = BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA1_ALGORITHM, NULL, 0);
        if (BCRYPT_SUCCESS(status)) {
            status = BCryptHash(provider, NULL, 0, (BYTE *)s.data, s.size, digest, sizeof(digest));
            BCryptCloseAlgorithmProvider(provider, 0);
        }
        if (!BCRYPT_SUCCESS(status)) ro_fail(&s, status == (NTSTATUS)0xc0000017 ? E_OUTOFMEMORY : HRESULT_FROM_NT(status));
        else {
            iid->Data1 = ((UINT32)digest[0] << 24) | ((UINT32)digest[1] << 16) | ((UINT32)digest[2] << 8) | digest[3];
            iid->Data2 = ((UINT16)digest[4] << 8) | digest[5];
            iid->Data3 = 0x5000 | (((UINT16)digest[6] & 15) << 8) | digest[7];
            __builtin_memcpy(iid->Data4, digest + 8, sizeof(iid->Data4));
            iid->Data4[0] = (iid->Data4[0] & 0x3f) | 0x80;
            if (extra) {*extra = s.data; s.data = NULL;}
        }
    }
    if (s.data) HeapFree(GetProcessHeap(), 0, s.data);
    return s.status;
}
const char *WINAPI RoParameterizedTypeExtraGetTypeSignature(const void *extra) {
    return extra ? (const char *)extra + 16 : NULL;
}
void WINAPI RoFreeParameterizedTypeExtra(void *extra) {if (extra) HeapFree(GetProcessHeap(), 0, extra);}
