#include <windows.h>
#include <mapidefs.h>
#include <mapicode.h>
#include <stdint.h>
#include "mapi_property_tag.h"
#include "guest_mapi_file_stream.inc"
#include "guest_mapi_storage_stream.inc"

/* 資料塊緊接在整排 SPropValue 後面。字串陣列及 SBinary 表可能未對齊。 */
_Static_assert(sizeof(SPropValue) == 8 + 2 * sizeof(void *), "SPropValue ABI");
_Static_assert(sizeof(SBinary) == 2 * sizeof(void *), "SBinary ABI");

enum Operation { VALUE_BYTES, PACKED_BYTES, COPY_VALUES, RELOCATE };
struct Walk {
    enum Operation op;
    BYTE *output;
    ULONG used;
    uintptr_t physical, old_base, new_base;
    int commit;
    int notification_layout;
    ULONG source_extent;
    BYTE *reloc_destination;
};

static int product(ULONG count, ULONG width, ULONG *out)
{
    if (width && count > UINT32_MAX / width) return 0;
    *out = count * width;
    return 1;
}

static ULONG fixed_width(unsigned type)
{
    switch (type) {
    case PT_I2: case PT_BOOLEAN: return 2;
    case PT_LONG: case PT_R4: case PT_ERROR: return 4;
    case PT_DOUBLE: case PT_CURRENCY: case PT_APPTIME: case PT_SYSTIME: case PT_I8: return 8;
    case PT_CLSID: return sizeof(GUID);
    default: return 0;
    }
}

static void copy_bytes(BYTE *dst, const BYTE *src, ULONG count)
{
    for (ULONG i = 0; i < count; ++i) dst[i] = src[i];
}

/* 讀取重定位前的指標一律透過目前實體緩衝區，亦可在磁碟格式中以零為基址。 */
static int address(const struct Walk *w, const void *stored, uintptr_t base, BYTE **out)
{
    uintptr_t p = (uintptr_t)stored;
    if (w->op == RELOCATE && p) {
        if (p < w->old_base) return 0;
        uintptr_t offset = p - w->old_base;
        if (offset > UINT32_MAX || offset > UINTPTR_MAX - base) return 0;
        p = base + offset;
    }
    *out = (BYTE *)p;
    return 1;
}

static int add_bytes(struct Walk *w, ULONG n)
{
    if (n > UINT32_MAX - w->used) return 0;
    w->used += n;
    return 1;
}

static int align_payload(struct Walk *w, ULONG alignment)
{
    if (!w->notification_layout) return 1;
    ULONG before = w->used, pad = (0u - before) & (alignment - 1);
    if (!add_bytes(w, pad)) return 0;
    if (w->op == COPY_VALUES)
        for (ULONG i = before; i < w->used; ++i) w->output[i] = 0;
    return 1;
}

/* 表格計入連續緩衝區大小，其描述元不屬於 UlPropSize 的值大小。 */
static int block(struct Walk *w, void *stored, ULONG n, int table,
                 BYTE **read_at, BYTE **write_at, BYTE **new_ptr)
{
    if (table && n && !align_payload(w, sizeof(void *))) return 0;
    ULONG offset = w->used;
    if ((!table || w->op != VALUE_BYTES) && !add_bytes(w, n)) return 0;
    if (!address(w, stored, w->physical, read_at)) return 0;
    if (n && (table || w->op != VALUE_BYTES) && IsBadReadPtr(*read_at, n)) return 0;
    *write_at = NULL;
    *new_ptr = NULL;
    if (w->op == COPY_VALUES) {
        *write_at = w->output + offset;
        *new_ptr = n || stored ? *write_at : NULL;
        if (n) copy_bytes(*write_at, *read_at, n);
    } else if (w->op == RELOCATE) {
        if (table && n && IsBadWritePtr(*read_at, n)) return 0;
        if (!address(w, stored, w->new_base, new_ptr)) return 0;
        if (w->notification_layout && stored) {
            uintptr_t at = (uintptr_t)*read_at - w->physical;
            if (at > UINT32_MAX - n) return 0;
            if (at + n > w->source_extent) w->source_extent = (ULONG)(at + n);
            if (w->commit) *write_at = w->reloc_destination + at;
        } else if (w->commit) *write_at = *read_at;
    }
    return 1;
}

static int payload(struct Walk *w, void *stored, ULONG size, BYTE **result)
{
    BYTE *src, *dst;
    return block(w, stored, size, 0, &src, &dst, result);
}

static int string_bytes(struct Walk *w, void *stored, int wide, ULONG *size)
{
    BYTE *p;
    if (!address(w, stored, w->physical, &p) || !p) return 0;
    ULONG width = wide ? 2 : 1;
    ULONG limit = UINT32_MAX / width;
    if (wide ? IsBadStringPtrW((LPCWSTR)p, limit) : IsBadStringPtrA((LPCSTR)p, limit)) return 0;
    for (ULONG i = 0; i < limit; ++i, p += width) {
        if (!p[0] && (!wide || !p[1])) {
            *size = (i + 1) * width;
            return 1;
        }
    }
    return 0;
}

static int variable_array(struct Walk *w, SPropValue *prop, unsigned type)
{
    ULONG count = prop->Value.bin.cb;
    ULONG stride = type == PT_BINARY ? sizeof(SBinary) : sizeof(void *);
    ULONG table_bytes;
    BYTE *src, *dst, *new_table;
    if (!product(count, stride, &table_bytes) ||
        !block(w, prop->Value.bin.lpb, table_bytes, 1, &src, &dst, &new_table)) return 0;
    for (ULONG i = 0; i < count; ++i) {
        BYTE *item = src + i * stride, *data;
        ULONG size;
        void *stored;
        if (type == PT_BINARY) {
            SBinary value;
            __builtin_memcpy(&value, item, sizeof(value));
            stored = value.lpb;
            size = value.cb;
        } else {
            __builtin_memcpy(&stored, item, sizeof(stored));
            if (!string_bytes(w, stored, type == PT_UNICODE, &size)) return 0;
        }
        if (type == PT_UNICODE && !align_payload(w, 2)) return 0;
        if (!payload(w, stored, size, &data)) return 0;
        if (dst) {
            BYTE *slot = dst + i * stride + (type == PT_BINARY ? offsetof(SBinary, lpb) : 0);
            __builtin_memcpy(slot, &data, sizeof(data));
        }
    }
    prop->Value.bin.lpb = new_table;
    return 1;
}

static int property(struct Walk *w, SPropValue *prop)
{
    unsigned type = PROP_TYPE(prop->ulPropTag), base = type & ~MV_FLAG;
    ULONG width = fixed_width(base), size;
    BYTE *data;
    if (!mapi_valid_property_tag(prop->ulPropTag)) return 0;
    if (type & MV_FLAG) {
        if (base == PT_BINARY || base == PT_STRING8 || base == PT_UNICODE)
            return variable_array(w, prop, base);
        if (!width || base == PT_BOOLEAN || base == PT_ERROR ||
            !product(prop->Value.bin.cb, width, &size)) return 0;
        if (size && !align_payload(w, base == PT_CLSID ? 4 : width)) return 0;
        if (!payload(w, prop->Value.bin.lpb, size, &data)) return 0;
        prop->Value.bin.lpb = data;
    } else if (base == PT_BINARY) {
        if (!payload(w, prop->Value.bin.lpb, prop->Value.bin.cb, &data)) return 0;
        prop->Value.bin.lpb = data;
    } else if (base == PT_STRING8 || base == PT_UNICODE || base == PT_CLSID) {
        size = width;
        if (base != PT_CLSID && !string_bytes(w, prop->Value.lpszA, base == PT_UNICODE, &size)) return 0;
        if (!align_payload(w, base == PT_CLSID ? 4 : base == PT_UNICODE ? 2 : 1)) return 0;
        if (!payload(w, prop->Value.lpszA, size, &data)) return 0;
        prop->Value.lpszA = (LPSTR)data;
    } else if (width) {
        if (w->op == VALUE_BYTES && !add_bytes(w, width)) return 0;
    } else if (base != PT_OBJECT && base != PT_NULL && base != PT_UNSPECIFIED) {
        return 0;
    }
    return 1;
}

#include "guest_mapi_notifications.inc"
#include "guest_mapi_advise.inc"
#include "guest_mapi_rtf_stream.inc"
#include "guest_mapi_tnef.inc"

/* 外層 Store Object EntryID 對齊至 DWORD，內層為提供者的原始位元組。 */
HRESULT WINAPI WrapStoreEntryID(ULONG flags, LPTSTR provider, ULONG original_size, LPENTRYID original,
                                ULONG *size, LPENTRYID *result)
{
    static const BYTE store_provider[16] = {
        0x38,0xa1,0xbb,0x10,0x05,0xe5,0x10,0x1a,0xa1,0xbb,0x08,0x00,0x2b,0x2a,0x56,0xc2
    };
    if (!size || !result) return MAPI_E_INVALID_PARAMETER;
    *size = 0;
    *result = NULL;
    if (!provider || !original || original_size < 4 + sizeof(MAPIUID) || (flags & ~MAPI_UNICODE))
        return MAPI_E_INVALID_PARAMETER;
    BOOL wide = (flags & MAPI_UNICODE) != 0;
    ULONG chars;
    if (wide) {
        int n = WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)provider, -1, NULL, 0, NULL, NULL);
        if (!n) return HRESULT_FROM_WIN32(GetLastError());
        chars = (ULONG)n;
    } else {
        chars = (ULONG)lstrlenA((LPCSTR)provider) + 1;
    }
    if (chars <= 1) return MAPI_E_INVALID_PARAMETER;
    const ULONG name_offset = 4 + sizeof(MAPIUID) + 2;
    if (chars > UINT32_MAX - name_offset - 3) return MAPI_E_TOO_BIG;
    ULONG offset = (name_offset + chars + 3) & ~3u;
    if (original_size > UINT32_MAX - offset) return MAPI_E_TOO_BIG;
    BYTE *wrapped = NULL;
    HRESULT hr = MAPIAllocateBuffer(offset + original_size, (void **)&wrapped);
    if (FAILED(hr)) return hr;
    for (ULONG i = 0; i < name_offset; ++i) wrapped[i] = 0;
    copy_bytes(wrapped + 4, store_provider, sizeof(store_provider));
    if (wide) {
        if (!WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)provider, -1, (LPSTR)wrapped + name_offset,
                                 (int)chars, NULL, NULL)) {
            hr = HRESULT_FROM_WIN32(GetLastError());
            MAPIFreeBuffer(wrapped);
            return hr;
        }
    } else {
        copy_bytes(wrapped + name_offset, (const BYTE *)provider, chars);
    }
    for (ULONG i = name_offset + chars; i < offset; ++i) wrapped[i] = 0;
    copy_bytes(wrapped + offset, (const BYTE *)original, original_size);
    *size = offset + original_size;
    *result = (LPENTRYID)wrapped;
    return S_OK;
}

static int walk_array(struct Walk *w, int count, const SPropValue *props, int strict)
{
    if (count < 0 || !props || !product((ULONG)count, sizeof(*props), &w->used) ||
        IsBadReadPtr(props, w->used)) return 0;
    for (int i = 0; i < count; ++i) {
        SPropValue value = props[i];
        unsigned type = PROP_TYPE(value.ulPropTag);
        if (strict && (type == PT_UNSPECIFIED || type == PT_NULL ||
            ((type == PT_BINARY || (type & MV_FLAG)) && !value.Value.bin.cb))) return 0;
        if (!property(w, &value)) return 0;
        if (w->commit) ((SPropValue *)w->output)[i] = value;
    }
    return 1;
}

ULONG WINAPI UlPropSize(LPSPropValue src)
{
    if (!src || IsBadReadPtr(src, sizeof(*src))) return 0;
    SPropValue value = *src;
    struct Walk w = {.op = VALUE_BYTES};
    return property(&w, &value) ? w.used : 0;
}

SCODE WINAPI ScCountProps(int count, LPSPropValue src, ULONG *size)
{
    struct Walk w = {.op = PACKED_BYTES};
    if (!count || (size && IsBadWritePtr(size, sizeof(*size))) ||
        !walk_array(&w, count, src, 1)) return E_INVALIDARG;
    if (size) *size = w.used;
    return S_OK;
}

SCODE WINAPI ScCopyProps(int count, LPSPropValue src, void *dst, ULONG *size)
{
    struct Walk w = {.op = PACKED_BYTES};
    if (!dst || (size && IsBadWritePtr(size, sizeof(*size))) ||
        !walk_array(&w, count, src, 0) || IsBadWritePtr(dst, w.used)) return E_INVALIDARG;
    w = (struct Walk){.op = COPY_VALUES, .output = dst, .commit = 1};
    if (!walk_array(&w, count, src, 0)) return E_INVALIDARG;
    if (size) *size = w.used;
    return S_OK;
}

SCODE WINAPI ScRelocProps(int count, LPSPropValue props, void *old_base, void *new_base, ULONG *size)
{
    struct Walk w = {.op = RELOCATE, .output = (BYTE *)props, .physical = (uintptr_t)props,
                     .old_base = (uintptr_t)old_base, .new_base = (uintptr_t)new_base};
    ULONG headers;
    if (count < 0 || !product((ULONG)count, sizeof(*props), &headers) || IsBadWritePtr(props, headers) ||
        (size && IsBadWritePtr(size, sizeof(*size))) || !walk_array(&w, count, props, 0)) return E_INVALIDARG;
    w.commit = 1;
    if (!walk_array(&w, count, props, 0)) return E_INVALIDARG;
    if (size) *size = w.used;
    return S_OK;
}

SCODE WINAPI PropCopyMore(LPSPropValue dst, LPSPropValue src, LPALLOCATEMORE allocate, LPVOID root)
{
    if (!allocate || IsBadReadPtr(src, sizeof(*src)) || IsBadWritePtr(dst, sizeof(*dst))) return E_INVALIDARG;
    SPropValue value = *src;
    if (!mapi_valid_property_tag(value.ulPropTag)) return MAPI_E_NO_SUPPORT;
    struct Walk w = {.op = PACKED_BYTES};
    if (!property(&w, &value)) return E_INVALIDARG;
    if (w.used) {
        void *data = NULL;
        SCODE sc = allocate(w.used, root, &data);
        if (FAILED(sc)) return sc;
        if (!data || IsBadWritePtr(data, w.used)) return E_OUTOFMEMORY;
        w = (struct Walk){.op = COPY_VALUES, .output = data, .commit = 1};
        value = *src;
        if (!property(&w, &value)) return E_INVALIDARG;
    }
    *dst = value;
    return S_OK;
}

SCODE WINAPI ScDupPropset(int count, LPSPropValue src, LPALLOCATEBUFFER allocate, LPSPropValue *out)
{
    ULONG size;
    void *data = NULL;
    if (!allocate || IsBadWritePtr(out, sizeof(*out))) return E_INVALIDARG;
    SCODE sc = ScCountProps(count, src, &size);
    if (FAILED(sc)) return sc;
    sc = allocate(size, &data);
    if (FAILED(sc)) return sc;
    if (!data) return E_OUTOFMEMORY;
    sc = ScCopyProps(count, src, data, NULL);
    if (SUCCEEDED(sc)) *out = data;
    return sc;
}

#include "guest_mapi_entry_id.inc"
#include "guest_mapi_validate.inc"
#include "guest_mapi_prop_data.inc"
#include "guest_mapi_table.inc"
#include "guest_mapi_display.inc"
#include "guest_mapi_ipm.inc"
#include "guest_mapi_imsg.inc"
#include "guest_mapi_rtf_sync.inc"
#include "guest_mapi_tnef_object.inc"
