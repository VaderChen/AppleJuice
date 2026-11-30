/* 已快取的工廠可以直接在常駐客體執行 QI。首次建立交給 COM 模組鎖與宿主慢路徑。 */
typedef Word (CALL *AtlFactoryLookup)(void *, const unsigned char *, const unsigned char *, void **);
static Word atl_cached_factory(unsigned kind, void *module, const unsigned char *clsid,
                               const unsigned char *iid, void **out) {
    Pointer *base = module;
    if (!base || !out || !clsid || !iid || !*(Word *)module) goto slow;
    *out = 0;
    int legacy = kind == 0;
    Pointer cursor = base[legacy ? 4 : 2];
    Pointer end = legacy ? 0 : base[3];
    unsigned stride = legacy ? (*(Word *)module == atl_module_v1_size(sizeof(Pointer)) ? 7 : 9) : 1;
    while (legacy ? cursor != 0 : cursor < end) {
        Pointer *entry = legacy ? (Pointer *)cursor : *(Pointer **)cursor;
        if (legacy && !entry[0]) break;
        cursor += stride * sizeof(Pointer);
        if (!entry || !entry[2] || !guid_equal(clsid, (const unsigned char *)entry[0])) continue;
        Pointer *cache = kind == 3 ? (Pointer *)entry[4] : entry + 4;
        Pointer factory = __atomic_load_n(cache, __ATOMIC_ACQUIRE);
        if (!factory) goto slow;
        if (kind == 3) {
            typedef Pointer (CALL *Decode)(Pointer);
            factory = ((Decode)GuestServiceFallbacks[33])(factory);
        }
        Word result = ((Three)(*(Pointer **)factory)[0])((void *)factory, iid, out);
        return !result && !*out ? 0x80040111U : result;
    }
    return 0x80040111U;
slow:
    return ((AtlFactoryLookup)GuestServiceFallbacks[34 + kind])(module, clsid, iid, out);
}
#define ATL_CLASS_GET(name,kind) \
    EXPORT name(void *module, const unsigned char *clsid, const unsigned char *iid, void **out) { \
        return atl_cached_factory(kind, module, clsid, iid, out); \
    }
#include "atl_class_objects.inc"
#undef ATL_CLASS_GET
