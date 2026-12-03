#include "guest_mapi_rtf_codec.inc"

typedef struct {
    IStream iface;
    LONG references;
    IStream *property;
    CRITICAL_SECTION lock;
    RtfBuffer plain;
    ULONG flags, position;
    BOOL loaded, writing, dirty;
    HRESULT read_status;
} RtfStream;

static ULONG WINAPI rtf_addref(IStream *self)
{
    return InterlockedIncrement(&((RtfStream *)self)->references);
}

static ULONG WINAPI rtf_release(IStream *self)
{
    RtfStream *s = (RtfStream *)self;
    ULONG count = InterlockedDecrement(&s->references);
    if (!count) {
        s->property->lpVtbl->Release(s->property);
        CoTaskMemFree(s->plain.bytes);
        DeleteCriticalSection(&s->lock);
        CoTaskMemFree(s);
    }
    return count;
}

static HRESULT WINAPI rtf_query(IStream *self, REFIID iid, void **out)
{
    static const GUID sequential = {0x0c733a30,0x2a1c,0x11ce,{0xad,0xe5,0,0xaa,0,0x44,0x77,0x3d}};
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_POINTER;
    if (!storage_iid(iid, 0) && !storage_iid(iid, 0x0c) && !InlineIsEqualGUID(iid, &sequential))
        return E_NOINTERFACE;
    rtf_addref(self);
    *out = self;
    return S_OK;
}

static HRESULT rtf_load(RtfStream *s)
{
    if (s->loaded) return s->read_status;
    RtfBuffer stored = {0};
    HRESULT hr;
    BYTE block[2048];
    for (;;) {
        ULONG got = 0;
        hr = s->property->lpVtbl->Read(s->property, block, sizeof(block), &got);
        if (FAILED(hr)) break;
        BOOL end = !got || hr == S_FALSE;
        if (got > sizeof(block)) { hr = STG_E_READFAULT; break; }
        hr = rtf_append(&stored, block, got);
        if (FAILED(hr) || end) break;
    }
    if (SUCCEEDED(hr) && (stored.size || !(s->flags & MAPI_MODIFY)))
        hr = rtf_decode(&stored, &s->plain);
    CoTaskMemFree(stored.bytes);
    s->loaded = TRUE;
    s->read_status = hr;
    return hr;
}

static HRESULT WINAPI rtf_read(IStream *self, void *data, ULONG n, ULONG *read)
{
    RtfStream *s = (RtfStream *)self;
    if (read) *read = 0;
    if (!n) return S_OK;
    if (!data) return STG_E_INVALIDPOINTER;
    EnterCriticalSection(&s->lock);
    HRESULT hr = rtf_load(s);
    if (SUCCEEDED(hr)) {
        ULONG count = s->plain.size - s->position;
        if (count > n) count = n;
        if (count) copy_bytes(data, s->plain.bytes + s->position, count);
        s->position += count;
        if (read) *read = count;
        hr = count == n ? S_OK : S_FALSE;
    }
    LeaveCriticalSection(&s->lock);
    return hr;
}

static HRESULT WINAPI rtf_write(IStream *self, const void *data, ULONG n, ULONG *written)
{
    RtfStream *s = (RtfStream *)self;
    if (written) *written = 0;
    if (!(s->flags & MAPI_MODIFY)) return STG_E_ACCESSDENIED;
    if (!data && n) return STG_E_INVALIDPOINTER;
    EnterCriticalSection(&s->lock);
    RtfBuffer next = s->plain;
    if (!s->writing) next.size = 0;
    HRESULT hr = rtf_append(&next, data, n);
    if (SUCCEEDED(hr)) {
        s->plain = next;
        s->position = next.size;
        s->writing = s->loaded = s->dirty = TRUE;
        s->read_status = S_OK;
        if (written) *written = n;
    }
    LeaveCriticalSection(&s->lock);
    return hr;
}

static HRESULT rtf_write_all(IStream *dst, const BYTE *bytes, ULONG size)
{
    while (size) {
        ULONG written = 0;
        HRESULT hr = dst->lpVtbl->Write(dst, bytes, size, &written);
        if (FAILED(hr)) return hr;
        if (!written || written > size) return STG_E_WRITEFAULT;
        size -= written;
        bytes += written;
    }
    return S_OK;
}

static HRESULT rtf_store(RtfStream *s)
{
    BOOL compressed = !(s->flags & STORE_UNCOMPRESSED_RTF);
    RtfBuffer encoded = {0};
    HRESULT hr = compressed ? rtf_compress(&s->plain, &encoded) : S_OK;
    const RtfBuffer *payload = compressed ? &encoded : &s->plain;
    if (SUCCEEDED(hr) && payload->size > UINT32_MAX - 12) hr = MAPI_E_TOO_BIG;
    if (SUCCEEDED(hr)) {
        ULONG header[] = {payload->size + 12, s->plain.size, compressed ? RTF_LZFU : RTF_MELA,
                          compressed ? rtf_crc(payload->bytes, payload->size) : 0};
        IStream *dst = s->property;
        LARGE_INTEGER start = {.QuadPart = 0};
        ULARGE_INTEGER size = {.QuadPart = sizeof(header) + (ULONGLONG)payload->size};
        hr = dst->lpVtbl->Seek(dst, start, STREAM_SEEK_SET, NULL);
        if (SUCCEEDED(hr)) hr = rtf_write_all(dst, (const BYTE *)header, sizeof(header));
        if (SUCCEEDED(hr)) hr = rtf_write_all(dst, payload->bytes, payload->size);
        if (SUCCEEDED(hr)) hr = dst->lpVtbl->SetSize(dst, size);
    }
    CoTaskMemFree(encoded.bytes);
    return hr;
}

static HRESULT WINAPI rtf_commit(IStream *self, DWORD flags)
{
    (void)flags;
    RtfStream *s = (RtfStream *)self;
    EnterCriticalSection(&s->lock);
    HRESULT hr = s->dirty ? rtf_store(s) : S_OK;
    if (SUCCEEDED(hr)) s->dirty = FALSE;
    LeaveCriticalSection(&s->lock);
    return hr;
}

static HRESULT WINAPI rtf_copy_to(IStream *self, IStream *dst, ULARGE_INTEGER size,
                                  ULARGE_INTEGER *read, ULARGE_INTEGER *written)
{
    if (read) read->QuadPart = 0;
    if (written) written->QuadPart = 0;
    if (!dst || dst == self) return STG_E_INVALIDPOINTER;
    BYTE block[1024];
    while (size.QuadPart) {
        ULONG want = size.QuadPart > sizeof(block) ? sizeof(block) : (ULONG)size.QuadPart;
        ULONG got = 0;
        HRESULT hr = rtf_read(self, block, want, &got);
        if (FAILED(hr)) return hr;
        if (read) read->QuadPart += got;
        ULONG sent = 0;
        while (sent < got) {
            ULONG n = 0;
            hr = dst->lpVtbl->Write(dst, block + sent, got - sent, &n);
            if (n > got - sent) return STG_E_WRITEFAULT;
            if (written) written->QuadPart += n;
            if (FAILED(hr)) return hr;
            if (!n) return STG_E_WRITEFAULT;
            sent += n;
        }
        size.QuadPart -= got;
        if (got < want) return S_FALSE;
    }
    return S_OK;
}

/* MAPI 定義這是整份本文的循序介面。任意位置存取、交易回復及區間鎖均不適用。 */
static HRESULT WINAPI rtf_seek(IStream *s, LARGE_INTEGER n, DWORD origin, ULARGE_INTEGER *at)
{ (void)s; (void)n; (void)origin; (void)at; return STG_E_INVALIDFUNCTION; }
static HRESULT WINAPI rtf_resize(IStream *s, ULARGE_INTEGER n)
{ (void)s; (void)n; return STG_E_INVALIDFUNCTION; }
static HRESULT WINAPI rtf_revert(IStream *s)
{ (void)s; return STG_E_INVALIDFUNCTION; }
static HRESULT WINAPI rtf_region(IStream *s, ULARGE_INTEGER at, ULARGE_INTEGER n, DWORD kind)
{ (void)s; (void)at; (void)n; (void)kind; return STG_E_INVALIDFUNCTION; }
static HRESULT WINAPI rtf_stat(IStream *s, STATSTG *info, DWORD flags)
{ (void)s; (void)info; (void)flags; return STG_E_INVALIDFUNCTION; }
static HRESULT WINAPI rtf_clone(IStream *s, IStream **out)
{ (void)s; if (out) *out = NULL; return STG_E_INVALIDFUNCTION; }
static IStreamVtbl rtf_vtable = {
    rtf_query, rtf_addref, rtf_release, rtf_read, rtf_write, rtf_seek, rtf_resize, rtf_copy_to,
    rtf_commit, rtf_revert, rtf_region, rtf_region, rtf_stat, rtf_clone
};

HRESULT WINAPI WrapCompressedRTFStream(IStream *property, ULONG flags, IStream **out)
{
    if (!out) return MAPI_E_INVALID_PARAMETER;
    *out = NULL;
    if (!property || (flags & ~(MAPI_MODIFY | STORE_UNCOMPRESSED_RTF))) return MAPI_E_INVALID_PARAMETER;
    RtfStream *s = CoTaskMemAlloc(sizeof(*s));
    if (!s) return E_OUTOFMEMORY;
    *s = (RtfStream){.iface = {&rtf_vtable}, .references = 1, .property = property, .flags = flags};
    InitializeCriticalSection(&s->lock);
    property->lpVtbl->AddRef(property);
    *out = &s->iface;
    return S_OK;
}
