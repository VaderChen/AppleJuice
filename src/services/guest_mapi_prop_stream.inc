/* IPropData::OpenProperty 的 IStream（由 guest_mapi_prop_data.inc 包含）。內容放在 CreateStreamOnHGlobal 的記憶體串流，
   PT_STRING8／PT_UNICODE 不含結尾 NUL；Commit 才把整段內容寫回屬性（字串補上結尾 NUL）並標成 DIRTY。
   未以 MAPI_MODIFY／MAPI_CREATE 開啟的串流唯讀：Write、SetSize、Commit 傳回 STG_E_ACCESSDENIED。Revert 重新載入目前的屬性值
   （屬性還不存在時清空）；Clone 共用同一份內容、型別與存取權。 */
typedef struct PropStream {
    IStream iface;
    LONG references;
    IStream *inner;
    PropData *owner; /* 持有 owner->iface 的一份參考 */
    ULONG tag;       /* PT_BINARY／PT_STRING8／PT_UNICODE */
    BOOL writable;
} PropStream;

static PropStream *prop_stream(IStream *iface) { return (PropStream *)iface; }

/* 以屬性目前的值（依 tag 的型別，字串必要時轉換）取代串流內容，位置回到開頭 */
static HRESULT prop_stream_fill(IStream *inner, PropData *d, ULONG tag)
{
    SizedSPropTagArray(1, one) = {1, {tag}};
    ULONG n = 0;
    LPSPropValue value = NULL;
    HRESULT hr = prop_get(d, (LPSPropTagArray)&one, 0, &n, &value);
    if (FAILED(hr)) return hr;
    hr = S_OK;
    const void *data = NULL;
    ULONG size = 0;
    switch (PROP_TYPE(value->ulPropTag)) {
    case PT_BINARY: data = value->Value.bin.lpb; size = value->Value.bin.cb; break;
    case PT_STRING8: data = value->Value.lpszA; size = data ? (ULONG)lstrlenA(value->Value.lpszA) : 0; break;
    case PT_UNICODE: data = value->Value.lpszW; size = data ? (ULONG)lstrlenW(value->Value.lpszW) * sizeof(WCHAR) : 0; break;
    case PT_ERROR: hr = value->Value.err; break;
    default: hr = MAPI_E_NOT_FOUND; break;
    }
    if (SUCCEEDED(hr)) {
        ULARGE_INTEGER empty = {{0, 0}};
        LARGE_INTEGER start = {{0, 0}};
        hr = inner->lpVtbl->SetSize(inner, empty);
        if (SUCCEEDED(hr)) hr = inner->lpVtbl->Seek(inner, start, STREAM_SEEK_SET, NULL);
        if (SUCCEEDED(hr) && size) {
            ULONG done = 0;
            hr = inner->lpVtbl->Write(inner, data, size, &done);
            if (SUCCEEDED(hr) && done != size) hr = STG_E_MEDIUMFULL;
        }
        if (SUCCEEDED(hr)) hr = inner->lpVtbl->Seek(inner, start, STREAM_SEEK_SET, NULL);
    }
    d->release(value);
    return hr;
}

static HRESULT prop_stream_wrap(PropData *d, IStream *inner, ULONG tag, BOOL writable, IStream **out);

static HRESULT WINAPI prop_stream_query(IStream *iface, REFIID iid, void **out)
{
    static const GUID sequential = {0x0c733a30, 0x2a1c, 0x11ce, {0xad, 0xe5, 0, 0xaa, 0, 0x44, 0x77, 0x3d}};
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid) return E_INVALIDARG;
    BOOL match = prop_ole_iid(iid, 0) || prop_ole_iid(iid, 0x0c);
    if (!match) {
        const BYTE *a = (const BYTE *)iid, *b = (const BYTE *)&sequential;
        match = TRUE;
        for (unsigned k = 0; k < sizeof(GUID) && match; ++k) match = a[k] == b[k];
    }
    if (!match) return E_NOINTERFACE;
    InterlockedIncrement(&prop_stream(iface)->references);
    *out = iface;
    return S_OK;
}

static ULONG WINAPI prop_stream_addref(IStream *iface)
{
    return (ULONG)InterlockedIncrement(&prop_stream(iface)->references);
}

static ULONG WINAPI prop_stream_release(IStream *iface)
{
    PropStream *p = prop_stream(iface);
    LONG left = InterlockedDecrement(&p->references);
    if (left) return (ULONG)left;
    p->inner->lpVtbl->Release(p->inner);
    p->owner->iface.lpVtbl->Release(&p->owner->iface);
    HeapFree(GetProcessHeap(), 0, p);
    return 0;
}

static HRESULT WINAPI prop_stream_read(IStream *iface, void *data, ULONG size, ULONG *done)
{
    IStream *inner = prop_stream(iface)->inner;
    return inner->lpVtbl->Read(inner, data, size, done);
}

static HRESULT WINAPI prop_stream_write(IStream *iface, const void *data, ULONG size, ULONG *done)
{
    PropStream *p = prop_stream(iface);
    if (done) *done = 0;
    if (!p->writable) return STG_E_ACCESSDENIED;
    return p->inner->lpVtbl->Write(p->inner, data, size, done);
}

static HRESULT WINAPI prop_stream_seek(IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *position)
{
    IStream *inner = prop_stream(iface)->inner;
    return inner->lpVtbl->Seek(inner, move, origin, position);
}

static HRESULT WINAPI prop_stream_set_size(IStream *iface, ULARGE_INTEGER size)
{
    PropStream *p = prop_stream(iface);
    if (!p->writable) return STG_E_ACCESSDENIED;
    return p->inner->lpVtbl->SetSize(p->inner, size);
}

static HRESULT WINAPI prop_stream_copy_to(IStream *iface, IStream *destination, ULARGE_INTEGER size, ULARGE_INTEGER *read,
                                          ULARGE_INTEGER *written)
{
    IStream *inner = prop_stream(iface)->inner;
    return inner->lpVtbl->CopyTo(inner, destination, size, read, written);
}

static HRESULT WINAPI prop_stream_commit(IStream *iface, DWORD flags)
{
    PropStream *p = prop_stream(iface);
    PropData *d = p->owner;
    (void)flags;
    if (!p->writable) return STG_E_ACCESSDENIED;
    STATSTG info;
    HRESULT hr = p->inner->lpVtbl->Stat(p->inner, &info, STATFLAG_NONAME);
    if (FAILED(hr)) return hr;
    if (info.cbSize.QuadPart > 0x7ffffff0u) return STG_E_MEDIUMFULL;
    const ULONG size = (ULONG)info.cbSize.QuadPart, type = PROP_TYPE(p->tag);
    if (type == PT_UNICODE && (size & 1)) return STG_E_INVALIDPARAMETER;
    const ULONG terminator = type == PT_STRING8 ? 1 : type == PT_UNICODE ? sizeof(WCHAR) : 0;
    BYTE *bytes = HeapAlloc(GetProcessHeap(), 0, size + terminator ? size + terminator : 1);
    if (!bytes) return E_OUTOFMEMORY;
    LARGE_INTEGER zero = {{0, 0}}, back;
    ULARGE_INTEGER position;
    hr = p->inner->lpVtbl->Seek(p->inner, zero, STREAM_SEEK_CUR, &position);
    if (SUCCEEDED(hr)) hr = p->inner->lpVtbl->Seek(p->inner, zero, STREAM_SEEK_SET, NULL);
    ULONG done = 0;
    if (SUCCEEDED(hr) && size) hr = p->inner->lpVtbl->Read(p->inner, bytes, size, &done);
    if (SUCCEEDED(hr) && done != size) hr = STG_E_READFAULT;
    back.QuadPart = (LONGLONG)position.QuadPart;
    if (SUCCEEDED(hr)) hr = p->inner->lpVtbl->Seek(p->inner, back, STREAM_SEEK_SET, NULL);
    LPSPropValue stored = NULL;
    if (SUCCEEDED(hr)) {
        for (ULONG i = 0; i < terminator; ++i) bytes[size + i] = 0;
        SPropValue value = {.ulPropTag = p->tag};
        if (type == PT_BINARY) {
            value.Value.bin.cb = size;
            value.Value.bin.lpb = bytes;
        } else if (type == PT_STRING8) {
            value.Value.lpszA = (LPSTR)bytes;
        } else {
            value.Value.lpszW = (LPWSTR)bytes;
        }
        hr = prop_store_value(d, &value, &stored);
    }
    if (SUCCEEDED(hr)) {
        EnterCriticalSection(&d->lock);
        const ULONG index = prop_find(d, PROP_ID(p->tag));
        if (d->access == IPROP_READONLY || (index < d->count && (d->items[index].access & IPROP_READONLY))) hr = STG_E_ACCESSDENIED;
        else hr = prop_put(d, stored);
        LeaveCriticalSection(&d->lock);
        if (FAILED(hr)) d->release(stored);
    }
    HeapFree(GetProcessHeap(), 0, bytes);
    return hr;
}

static HRESULT WINAPI prop_stream_revert(IStream *iface)
{
    PropStream *p = prop_stream(iface);
    if (!p->writable) return S_OK;
    HRESULT hr = prop_stream_fill(p->inner, p->owner, p->tag);
    if (hr == MAPI_E_NOT_FOUND) {
        ULARGE_INTEGER empty = {{0, 0}};
        LARGE_INTEGER start = {{0, 0}};
        hr = p->inner->lpVtbl->SetSize(p->inner, empty);
        if (SUCCEEDED(hr)) hr = p->inner->lpVtbl->Seek(p->inner, start, STREAM_SEEK_SET, NULL);
    }
    return hr;
}

static HRESULT WINAPI prop_stream_lock(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD kind)
{
    IStream *inner = prop_stream(iface)->inner;
    return inner->lpVtbl->LockRegion(inner, offset, size, kind);
}

static HRESULT WINAPI prop_stream_unlock(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD kind)
{
    IStream *inner = prop_stream(iface)->inner;
    return inner->lpVtbl->UnlockRegion(inner, offset, size, kind);
}

static HRESULT WINAPI prop_stream_stat(IStream *iface, STATSTG *info, DWORD flags)
{
    PropStream *p = prop_stream(iface);
    HRESULT hr = p->inner->lpVtbl->Stat(p->inner, info, flags);
    if (SUCCEEDED(hr)) info->grfMode = p->writable ? STGM_READWRITE : STGM_READ;
    return hr;
}

static HRESULT WINAPI prop_stream_clone(IStream *iface, IStream **out)
{
    PropStream *p = prop_stream(iface);
    if (!out) return E_POINTER;
    *out = NULL;
    IStream *inner = NULL;
    HRESULT hr = p->inner->lpVtbl->Clone(p->inner, &inner);
    if (FAILED(hr)) return hr;
    if (!inner) return E_OUTOFMEMORY;
    hr = prop_stream_wrap(p->owner, inner, p->tag, p->writable, out);
    inner->lpVtbl->Release(inner);
    return hr;
}

static IStreamVtbl prop_stream_vtable = {
    prop_stream_query, prop_stream_addref, prop_stream_release, prop_stream_read, prop_stream_write, prop_stream_seek,
    prop_stream_set_size, prop_stream_copy_to, prop_stream_commit, prop_stream_revert, prop_stream_lock, prop_stream_unlock,
    prop_stream_stat, prop_stream_clone,
};

/* 取得 inner 的一份參考與 owner 的一份參考 */
static HRESULT prop_stream_wrap(PropData *d, IStream *inner, ULONG tag, BOOL writable, IStream **out)
{
    PropStream *p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p));
    if (!p) return E_OUTOFMEMORY;
    p->iface.lpVtbl = &prop_stream_vtable;
    p->references = 1;
    inner->lpVtbl->AddRef(inner);
    p->inner = inner;
    d->iface.lpVtbl->AddRef(&d->iface);
    p->owner = d;
    p->tag = tag;
    p->writable = writable;
    *out = &p->iface;
    return S_OK;
}

static HRESULT WINAPI prop_open_property(IPropData *iface, ULONG tag, LPCIID iid, ULONG options, ULONG flags, LPUNKNOWN *out)
{
    PropData *d = prop_data(iface);
    (void)options; /* IStream 的 STGM 選項：存取權改由 MAPI_MODIFY／MAPI_CREATE 決定 */
    if (!out) return prop_result(d, "OpenProperty", MAPI_E_INVALID_PARAMETER);
    *out = NULL;
    if (!iid || IsBadReadPtr(iid, sizeof(IID))) return prop_result(d, "OpenProperty", MAPI_E_INVALID_PARAMETER);
    if (flags & ~(MAPI_MODIFY | MAPI_CREATE | STREAM_APPEND | MAPI_DEFERRED_ERRORS)) return prop_result(d, "OpenProperty", MAPI_E_UNKNOWN_FLAGS);
    const ULONG type = PROP_TYPE(tag);
    const BOOL writable = (flags & (MAPI_MODIFY | MAPI_CREATE)) != 0;
    EnterCriticalSection(&d->lock);
    const ULONG index = prop_find(d, PROP_ID(tag));
    const BOOL exists = index < d->count, object = exists && !d->items[index].value;
    const ULONG stored = exists ? PROP_TYPE(d->items[index].tag) : PT_UNSPECIFIED;
    const BOOL read_only = d->access == IPROP_READONLY || (exists && (d->items[index].access & IPROP_READONLY));
    LeaveCriticalSection(&d->lock);
    HRESULT hr = S_OK;
    if (type == PT_UNSPECIFIED) hr = MAPI_E_INVALID_PARAMETER; /* 文件：標籤須指定型別 */
    else if (type == PT_OBJECT) hr = object ? MAPI_E_NO_SUPPORT : MAPI_E_NOT_FOUND; /* 佔位沒有可交出的物件 */
    else if (!prop_ole_iid(iid, 0x0c) || (type != PT_BINARY && type != PT_STRING8 && type != PT_UNICODE)) hr = MAPI_E_INTERFACE_NOT_SUPPORTED;
    else if (writable && read_only) hr = MAPI_E_NO_ACCESS;
    else if (!(flags & MAPI_CREATE) && (!exists || object ||
             !(stored == type || (prop_string_type(stored) && prop_string_type(type) && !(stored & MV_FLAG))))) hr = MAPI_E_NOT_FOUND;
    if (FAILED(hr)) return prop_result(d, "OpenProperty", hr);
    IStream *inner = NULL;
    hr = CreateStreamOnHGlobal(NULL, TRUE, &inner);
    if (SUCCEEDED(hr) && !inner) hr = MAPI_E_NOT_ENOUGH_MEMORY;
    /* MAPI_CREATE：捨棄現有值，從空內容開始 */
    if (SUCCEEDED(hr) && !(flags & MAPI_CREATE)) hr = prop_stream_fill(inner, d, tag);
    if (SUCCEEDED(hr) && (flags & STREAM_APPEND)) {
        LARGE_INTEGER zero = {{0, 0}};
        hr = inner->lpVtbl->Seek(inner, zero, STREAM_SEEK_END, NULL);
    }
    IStream *stream = NULL;
    if (SUCCEEDED(hr)) hr = prop_stream_wrap(d, inner, tag, writable, &stream);
    if (inner) inner->lpVtbl->Release(inner);
    if (FAILED(hr)) return prop_result(d, "OpenProperty", hr);
    *out = (LPUNKNOWN)stream;
    return S_OK;
}
