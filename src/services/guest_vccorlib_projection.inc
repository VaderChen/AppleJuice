/* 無公開資料欄位的 C++/CX 基底與中繼資料屬性。衍生類別可接著安裝自己的虛擬表。 */
typedef struct { void **vtable; CxControl *control; IUnknown *marshal; } CxBase;
typedef struct {
    void **const *views;
    const void *rtti;
    unsigned parent;
    const WCHAR *runtime;
} CxBaseClass;
extern int __cdecl cx_projected_cast(void *, const void *, const void *);
#define CX_BASE(tag, symbol, parent, runtime) \
    extern void **const cx_views_##tag[]; extern const unsigned char cx_rtti_##tag[];
#define CX_ATTRIBUTE(tag, symbol, parent, runtime, display, hash) CX_BASE(tag, symbol, parent, runtime)
#include "vccorlib_projection_types.inc"
#undef CX_BASE
#define CX_BASE(tag, symbol, parent, runtime) CxBase_##tag,
enum {
#include "vccorlib_projection_types.inc"
    CxBaseCount
};
#undef CX_BASE
#define CX_BASE(tag, symbol, parent, runtime) {cx_views_##tag, cx_rtti_##tag, CxBase_##parent, runtime},
static const CxBaseClass cx_base_classes[] = {
#include "vccorlib_projection_types.inc"
};
#undef CX_BASE
#undef CX_ATTRIBUTE

static unsigned cx_base_kind(const CxBase *object) {
    for (unsigned i = 0; i < ARRAYSIZE(cx_base_classes); ++i)
        if (object->vtable == cx_base_classes[i].views[0]) return i;
    return CxBaseCount;
}

static unsigned char cx_base_matches(IUnknown *other, unsigned required) {
    IUnknown *identity = cx_view(other, &cx_unknown);
    if (!identity) return 0;
    unsigned kind = cx_base_kind((CxBase *)identity);
    /* 呼叫端仍持有 other，同一個 IUnknown 身分在此期間有效。 */
    IUnknown_Release(identity);
    if (kind == CxBaseCount)
        return cx_projected_cast(identity, cx_rtti_Object, cx_base_classes[required].rtti) != 0;
    while (kind != required && kind != CxBase_Object) kind = cx_base_classes[kind].parent;
    return kind == required;
}

/* Heap::Allocate(offset,size) 已將強／弱控制塊放在編譯器指定的位置。普通
 * Heap::Allocate(size) 的直接建構者在使用強引用時，才需要獨立控制塊。 */
static SRWLOCK cx_base_control_lock = SRWLOCK_INIT;
static CxControl *cx_base_control(CxBase *self) {
    CxControl *control = InterlockedCompareExchangePointer((void *volatile *)&self->control, NULL, NULL);
    if (control) return control;
    AcquireSRWLockExclusive(&cx_base_control_lock);
    control = self->control;
    if (!control) {
        control = cx_storage_try(sizeof(*control), 0, 0);
        if (control) {
            cx_control_init(control, (IUnknown *)self, 0, 0, 0);
            InterlockedExchangePointer((void *volatile *)&self->control, control);
            cx_track_control(control);
        }
    }
    ReleaseSRWLockExclusive(&cx_base_control_lock);
    return control;
}

/* 基底建構只安裝本層的表，不碰衍生類別的資料或預置引用。 */
#define CX_BASE(tag, symbol, parent, runtime) \
    CxBase *cx_construct_##tag(CxBase *self) { self->vtable = cx_views_##tag[0]; return self; }
#define CX_ATTRIBUTE(tag, symbol, parent, runtime, display, hash) \
    CX_BASE(tag, symbol, parent, runtime) \
    int cx_attr_GetHashCode_##tag(CxBase *self) { (void)self; return hash; } \
    HSTRING cx_attr_ToString_##tag(CxBase *self) { (void)self; return cx_string_copy(display, ARRAYSIZE(display) - 1); } \
    unsigned char cx_attr_Equals_##tag(CxBase *self, IUnknown *other) { (void)self; return cx_base_matches(other, CxBase_##tag); }
#include "vccorlib_projection_types.inc"
#undef CX_BASE
#undef CX_ATTRIBUTE

ULONG WINAPI cx_base_addref(CxBase *self) {
    CxControl *control = cx_base_control(self);
    if (!control) cx_raise(E_OUTOFMEMORY);
    return InterlockedIncrement(&control->strong);
}
HRESULT WINAPI cx_base_qi(CxBase *self, REFIID iid, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (cx_guid_is(iid, &cx_marshal)) {
        InterlockedCompareExchangePointer((void *volatile *)&self->marshal, (void *)(uintptr_t)-1, NULL);
        return winrt_query_ftm((IUnknown *)self, &self->marshal, iid, out);
    }
    if (!cx_guid_is(iid, &cx_unknown) && !cx_guid_is(iid, &cx_inspectable) && !cx_guid_is(iid, &cx_agile))
        return E_NOINTERFACE;
    CxControl *control = cx_base_control(self);
    if (!control) return E_OUTOFMEMORY;
    InterlockedIncrement(&control->strong);
    *out = self;
    return S_OK;
}
ULONG WINAPI cx_base_release(CxBase *self) {
    CxControl *control = self->control;
    if (!control) {
        if (self->marshal && self->marshal != (IUnknown *)(uintptr_t)-1) IUnknown_Release(self->marshal);
        cx_storage_free(self);
        return 0;
    }
    ULONG count = InterlockedDecrement(&control->strong);
    if (!count) {
        InterlockedExchange(&control->strong, (LONG)0xc0000000U);
        if (self->marshal && self->marshal != (IUnknown *)(uintptr_t)-1) IUnknown_Release(self->marshal);
        cx_control_release_target(control);
        cx_control_release(control);
    }
    return count;
}
HRESULT WINAPI cx_base_iids(CxBase *self, ULONG *count, GUID **out) { return cx_ex_iids(self, count, out); }
HRESULT WINAPI cx_base_class(CxBase *self, HSTRING *out) {
    if (!out) return E_POINTER;
    unsigned kind = cx_base_kind(self);
    const WCHAR *name = cx_base_classes[kind == CxBaseCount ? CxBase_Object : kind].runtime;
    return WindowsCreateString(name, (UINT32)lstrlenW(name), out);
}
HRESULT WINAPI cx_base_trust(CxBase *self, int *level) { return cx_ex_trust(self, level); }
