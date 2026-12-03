/* 每個檢視有獨立位置。共享 IStream 上的定位和傳輸，在該 COM context 內一起完成。 */
typedef enum { read_io, write_io, flush_io, size_io, resize_io } IoKind;
typedef struct {
    LONG refs;
    CRITICAL_SECTION io;
    ApartmentRef *source, *destination;
    const WCHAR *runtime_name;
    BOOL readable, writable;
} Storage;
typedef struct {
    Object object;
    SRWLOCK lock;
    Storage *storage;
    UINT64 position;
    BOOL busy;
} Endpoint;

static Storage *hold_storage(Storage *s) {
    if (s)
        InterlockedIncrement(&s->refs);
    return s;
}
static void release_storage(Storage *s) {
    if (!s || InterlockedDecrement(&s->refs))
        return;
    release_ref(s->source);
    release_ref(s->destination);
    DeleteCriticalSection(&s->io);
    dispose_memory(s);
}
typedef struct {
    Storage *storage;
    IoKind kind;
    UINT64 offset;
    BYTE *bytes;
    ULONG count, transferred;
} IoRequest;

static HRESULT transfer_here(IUnknown *u, void *data) {
    IoRequest *r = data;
    IStream *stm = (IStream *)u;
    HRESULT hr;
    EnterCriticalSection(&r->storage->io);
    if (r->kind == size_io) {
        STATSTG stat = {0};
        hr = IStream_Stat(stm, &stat, STATFLAG_NONAME);
        if (SUCCEEDED(hr))
            r->offset = stat.cbSize.QuadPart;
    } else if (r->kind == resize_io) {
        ULARGE_INTEGER size = {.QuadPart = r->offset};
        hr = IStream_SetSize(stm, size);
    } else if (r->kind == flush_io) {
        hr = IStream_Commit(stm, STGC_DEFAULT);
    } else {
        LARGE_INTEGER pos = {.QuadPart = (LONGLONG)r->offset};
        hr = IStream_Seek(stm, pos, STREAM_SEEK_SET, NULL);
        if (SUCCEEDED(hr)) {
            if (r->kind == read_io)
                hr = IStream_Read(stm, r->bytes, r->count, &r->transferred);
            else
                hr = IStream_Write(stm, r->bytes, r->count, &r->transferred);
        }
    }
    LeaveCriticalSection(&r->storage->io);
    return hr;
}
static ApartmentRef *io_target(Storage *s, IoKind kind) {
    return kind == read_io || kind == size_io ? s->source : s->destination;
}
static HRESULT storage_io(IoRequest *r) { return with_ref(io_target(r->storage, r->kind), transfer_here, r); }
static Storage *endpoint_storage(Endpoint *e) {
    AcquireSRWLockShared(&e->lock);
    Storage *s = hold_storage(e->storage);
    ReleaseSRWLockShared(&e->lock);
    return s;
}
static void destroy_endpoint(Object *o) { release_storage(((Endpoint *)o)->storage); }
static HRESULT WINAPI endpoint_close(IClosable *self) {
    Endpoint *e = (Endpoint *)owner(self);
    AcquireSRWLockExclusive(&e->lock);
    Storage *s = e->storage;
    e->storage = NULL;
    ReleaseSRWLockExclusive(&e->lock);
    release_storage(s);
    return S_OK;
}
INSPECT_METHODS(IRandomAccessStream, random)
INSPECT_METHODS(IInputStream, input)
INSPECT_METHODS(IOutputStream, output)
INSPECT_METHODS(IClosable, closable)

static HRESULT make_endpoint(Storage *, UINT64, REFIID, REFIID, void **);
static HRESULT endpoint_at(Endpoint *e, UINT64 pos, REFIID kind, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    Storage *s = endpoint_storage(e);
    if (!s)
        return RO_E_CLOSED;
    HRESULT hr = make_endpoint(s, pos, kind, kind, out);
    release_storage(s);
    return hr;
}
static HRESULT WINAPI random_input(IRandomAccessStream *self, UINT64 pos, IInputStream **out) {
    return endpoint_at((Endpoint *)owner(self), pos, &stream_input, (void **)out);
}
static HRESULT WINAPI random_output(IRandomAccessStream *self, UINT64 pos, IOutputStream **out) {
    return endpoint_at((Endpoint *)owner(self), pos, &stream_output, (void **)out);
}
static HRESULT WINAPI random_clone(IRandomAccessStream *self, IRandomAccessStream **out) {
    return endpoint_at((Endpoint *)owner(self), 0, &stream_random, (void **)out);
}
static HRESULT WINAPI random_get_pos(IRandomAccessStream *self, UINT64 *out) {
    if (!out)
        return E_POINTER;
    Endpoint *e = (Endpoint *)owner(self);
    AcquireSRWLockShared(&e->lock);
    HRESULT hr = e->storage ? S_OK : RO_E_CLOSED;
    *out = e->position;
    ReleaseSRWLockShared(&e->lock);
    return hr;
}
static HRESULT WINAPI random_seek(IRandomAccessStream *self, UINT64 pos) {
    Endpoint *e = (Endpoint *)owner(self);
    AcquireSRWLockExclusive(&e->lock);
    HRESULT hr = !e->storage ? RO_E_CLOSED : e->busy ? E_ILLEGAL_METHOD_CALL : S_OK;
    if (SUCCEEDED(hr))
        e->position = pos;
    ReleaseSRWLockExclusive(&e->lock);
    return hr;
}
static HRESULT stream_size(IRandomAccessStream *self, UINT64 *size, IoKind kind) {
    if (!size)
        return E_POINTER;
    Storage *s = endpoint_storage((Endpoint *)owner(self));
    if (!s)
        return RO_E_CLOSED;
    IoRequest r = {.storage = s, .kind = kind, .offset = kind == size_io ? 0 : *size};
    HRESULT hr = kind == resize_io && !s->writable ? E_ACCESSDENIED : storage_io(&r);
    if (SUCCEEDED(hr) && kind == size_io)
        *size = r.offset;
    release_storage(s);
    return hr;
}
static HRESULT WINAPI random_get_size(IRandomAccessStream *self, UINT64 *v) { return stream_size(self, v, size_io); }
static HRESULT WINAPI random_put_size(IRandomAccessStream *self, UINT64 v) { return stream_size(self, &v, resize_io); }
static HRESULT capability(IRandomAccessStream *self, BOOL write, boolean *out) {
    if (!out)
        return E_POINTER;
    Storage *s = endpoint_storage((Endpoint *)owner(self));
    if (!s)
        return RO_E_CLOSED;
    *out = write ? s->writable : s->readable;
    release_storage(s);
    return S_OK;
}
static HRESULT WINAPI random_can_read(IRandomAccessStream *self, boolean *v) { return capability(self, FALSE, v); }
static HRESULT WINAPI random_can_write(IRandomAccessStream *self, boolean *v) { return capability(self, TRUE, v); }
static HRESULT WINAPI input_read(IInputStream *, IBuffer *, UINT32, InputStreamOptions, ReadOp **);
static HRESULT WINAPI output_write(IOutputStream *, IBuffer *, WriteOp **);
static HRESULT WINAPI output_flush(IOutputStream *, FlushOp **);
static IRandomAccessStreamVtbl random_vt = {INSPECT_SLOTS(random), random_get_size, random_put_size, random_input,
                                            random_output,         random_get_pos,  random_seek,     random_clone,
                                            random_can_read,       random_can_write};
static IInputStreamVtbl input_vt = {INSPECT_SLOTS(input), input_read};
static IOutputStreamVtbl output_vt = {INSPECT_SLOTS(output), output_write, output_flush};
static IClosableVtbl closable_vt = {INSPECT_SLOTS(closable), endpoint_close};
static HRESULT make_endpoint(Storage *s, UINT64 pos, REFIID kind, REFIID iid, void **out) {
    static const Binding all[] = {{&stream_random, &random_vt},
                                  {&stream_input, &input_vt},
                                  {&stream_output, &output_vt},
                                  {&stream_closable, &closable_vt}};
    static const Binding in[] = {{&stream_input, &input_vt}, {&stream_closable, &closable_vt}};
    static const Binding write[] = {{&stream_output, &output_vt}, {&stream_closable, &closable_vt}};
    const Binding *bindings = all;
    unsigned count = 4;
    if (kind == &stream_input) {
        if (!s->readable)
            return E_ACCESSDENIED;
        bindings = in;
        count = 2;
    } else if (kind == &stream_output) {
        if (!s->writable)
            return E_ACCESSDENIED;
        bindings = write;
        count = 2;
    }
    Endpoint *e = alloc_zero(sizeof(*e));
    if (!e)
        return E_OUTOFMEMORY;
    init_object(&e->object, bindings, count, count, s->runtime_name, destroy_endpoint);
    e->storage = hold_storage(s);
    e->position = pos;
    return publish(&e->object, iid, out);
}

static HRESULT make_stream_over(IStream *stm, BSOS_OPTIONS options, const WCHAR *name, REFIID iid, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!stm || !iid || (options != BSOS_DEFAULT && options != BSOS_PREFERDESTINATIONSTREAM))
        return E_INVALIDARG;
    STATSTG stat = {0};
    HRESULT hr = IStream_Stat(stm, &stat, STATFLAG_NONAME);
    if (FAILED(hr))
        return hr;
    DWORD mode = stat.grfMode & 3;
    if (mode > STGM_READWRITE)
        return STG_E_INVALIDFLAG;
    Storage *s = alloc_zero(sizeof(*s));
    if (!s)
        return E_OUTOFMEMORY;
    s->refs = 1;
    s->runtime_name = name;
    InitializeCriticalSection(&s->io);
    s->readable = mode != STGM_WRITE;
    s->writable = mode != STGM_READ;
    hr = capture((IUnknown *)stm, &s->source);
    if (SUCCEEDED(hr) && options == BSOS_PREFERDESTINATIONSTREAM) {
        IDestinationStreamFactory *f = NULL;
        hr = IStream_QueryInterface(stm, &stream_destination, (void **)&f);
        if (hr == E_NOINTERFACE)
            hr = S_OK;
        else if (SUCCEEDED(hr)) {
            IStream *dest = NULL;
            hr = IDestinationStreamFactory_GetDestinationStream(f, &dest);
            if (SUCCEEDED(hr))
                hr = dest ? capture((IUnknown *)dest, &s->destination) : E_UNEXPECTED;
            if (dest)
                IStream_Release(dest);
            IDestinationStreamFactory_Release(f);
            if (SUCCEEDED(hr))
                s->writable = TRUE;
        }
    }
    if (!s->destination)
        s->destination = hold_ref(s->source);
    if (SUCCEEDED(hr))
        hr = make_endpoint(s, 0, &stream_random, iid, out);
    release_storage(s);
    return hr;
}
HRESULT WINAPI CreateRandomAccessStreamOverStream(IStream *stm, BSOS_OPTIONS options, REFIID iid, void **out) {
    return make_stream_over(stm, options, L"Windows.Storage.Streams.RandomAccessStreamOverStream", iid, out);
}
HRESULT WINAPI CreateRandomAccessStreamOnFile(PCWSTR path, DWORD mode, REFIID iid, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!path || !*path || !iid || mode > 1)
        return E_INVALIDARG;
    IStream *stm = NULL;
    HRESULT hr = SHCreateStreamOnFileEx(path, (mode ? STGM_READWRITE : STGM_READ) | STGM_SHARE_DENY_NONE,
                                        FILE_ATTRIBUTE_NORMAL, FALSE, NULL, &stm);
    if (SUCCEEDED(hr)) {
        hr = CreateRandomAccessStreamOverStream(stm, BSOS_DEFAULT, iid, out);
        IStream_Release(stm);
    }
    return hr;
}
