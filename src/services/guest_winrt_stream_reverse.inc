/* 同步 COM 呼叫以完成通知等待任意 WinRT 實作，STA 等待期間允許 COM 派送。 */
typedef struct {
    Object object;
    HANDLE event;
} Waiter;
static void destroy_waiter(Object *o) { CloseHandle(((Waiter *)o)->event); }
#define WAIT_HANDLER(T, O, p)                                                                                          \
    UNKNOWN_METHODS(T, p)                                                                                              \
    static HRESULT WINAPI p##_invoke(T *s, O *op, AsyncStatus status) {                                                \
        (void)op;                                                                                                      \
        (void)status;                                                                                                  \
        return SetEvent(((Waiter *)owner(s))->event) ? S_OK : HRESULT_FROM_WIN32(GetLastError());                      \
    }
WAIT_HANDLER(ReadDone, ReadOp, read_wait)
WAIT_HANDLER(WriteDone, WriteOp, write_wait)
WAIT_HANDLER(FlushDone, FlushOp, flush_wait)
static IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32Vtbl rd_wait_vt = {UNKNOWN_SLOTS(read_wait),
                                                                                    read_wait_invoke};
static IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32Vtbl wr_wait_vt = {UNKNOWN_SLOTS(write_wait),
                                                                                   write_wait_invoke};
static IAsyncOperationCompletedHandler_booleanVtbl fl_wait_vt = {UNKNOWN_SLOTS(flush_wait), flush_wait_invoke};

static HRESULT await_operation(IUnknown *op, IoKind kind) {
    if (!op)
        return E_UNEXPECTED;
    IAsyncInfo *info = NULL;
    HRESULT hr = IUnknown_QueryInterface(op, &stream_info, (void **)&info);
    if (FAILED(hr))
        return hr;
    AsyncStatus status = Started;
    hr = IAsyncInfo_get_Status(info, &status);
    IAsyncInfo_Release(info);
    if (FAILED(hr) || status != Started)
        return hr;
    static const Binding read[] = {{&stream_read_done, &rd_wait_vt}, {&IID_IAgileObject, &rd_wait_vt}};
    static const Binding write[] = {{&stream_write_done, &wr_wait_vt}, {&IID_IAgileObject, &wr_wait_vt}};
    static const Binding flush[] = {{&stream_flush_done, &fl_wait_vt}, {&IID_IAgileObject, &fl_wait_vt}};
    Waiter *w = alloc_zero(sizeof(*w));
    if (!w)
        return E_OUTOFMEMORY;
    w->event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!w->event) {
        hr = HRESULT_FROM_WIN32(GetLastError());
        dispose_memory(w);
        return hr;
    }
    init_object(&w->object, kind == read_io ? read : kind == write_io ? write : flush, 2, 0, NULL, destroy_waiter);
    void *handler = &w->object.view[0];
    switch (kind) {
    case read_io:
        hr = ((ReadOp *)op)->lpVtbl->put_Completed((ReadOp *)op, handler);
        break;
    case write_io:
        hr = ((WriteOp *)op)->lpVtbl->put_Completed((WriteOp *)op, handler);
        break;
    default:
        hr = ((FlushOp *)op)->lpVtbl->put_Completed((FlushOp *)op, handler);
        break;
    }
    if (SUCCEEDED(hr)) {
        DWORD index;
        hr = CoWaitForMultipleHandles(COWAIT_DISPATCH_CALLS | COWAIT_DISPATCH_WINDOW_MESSAGES, INFINITE, 1, &w->event,
                                      &index);
        if (hr == CO_E_NOTINITIALIZED)
            hr = WaitForSingleObject(w->event, INFINITE) == WAIT_OBJECT_0 ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    drop(&w->object);
    return hr;
}

typedef struct {
    Object object;
    ApartmentRef *random;
    LONG busy;
} ComStream;
static void destroy_com_stream(Object *o) { release_ref(((ComStream *)o)->random); }
UNKNOWN_METHODS(IStream, com)
static HRESULT acquire_random(IStream *self, IRandomAccessStream **random) {
    ComStream *s = (ComStream *)owner(self);
    if (InterlockedCompareExchange(&s->busy, 1, 0))
        return STG_E_INUSE;
    HRESULT hr = get_ref(s->random, &stream_random, (void **)random);
    if (FAILED(hr))
        InterlockedExchange(&s->busy, 0);
    return hr;
}
static void release_random(IStream *self, IRandomAccessStream *random) {
    IRandomAccessStream_Release(random);
    InterlockedExchange(&((ComStream *)owner(self))->busy, 0);
}
static HRESULT get_bytes(IBuffer *b, IBufferByteAccess **access, BYTE **bytes) {
    HRESULT hr = IBuffer_QueryInterface(b, &stream_byte_access, (void **)access);
    if (SUCCEEDED(hr))
        hr = IBufferByteAccess_Buffer(*access, bytes);
    return SUCCEEDED(hr) && !*bytes ? E_POINTER : hr;
}
static HRESULT read_at(IRandomAccessStream *r, UINT64 pos, IBuffer *buffer, void *dst, ULONG count, ULONG *got) {
    IInputStream *input = NULL;
    ReadOp *op = NULL;
    IBuffer *result = NULL;
    IBufferByteAccess *access = NULL;
    HRESULT hr = IRandomAccessStream_GetInputStreamAt(r, pos, &input);
    if (SUCCEEDED(hr))
        hr = IInputStream_ReadAsync(input, buffer, count, InputStreamOptions_None, &op);
    if (SUCCEEDED(hr))
        hr = await_operation((IUnknown *)op, read_io);
    if (SUCCEEDED(hr))
        hr = op->lpVtbl->GetResults(op, &result);
    UINT32 length = 0;
    if (SUCCEEDED(hr))
        hr = result ? IBuffer_get_Length(result, &length) : E_UNEXPECTED;
    if (SUCCEEDED(hr) && length > count)
        hr = E_UNEXPECTED;
    if (SUCCEEDED(hr) && length) {
        BYTE *bytes = NULL;
        hr = get_bytes(result, &access, &bytes);
        if (SUCCEEDED(hr))
            CopyMemory(dst, bytes, length);
    }
    if (SUCCEEDED(hr))
        *got = length;
    if (access)
        IBufferByteAccess_Release(access);
    if (result)
        IBuffer_Release(result);
    if (op)
        op->lpVtbl->Release(op);
    if (input)
        IInputStream_Release(input);
    return hr;
}
static HRESULT write_at(IRandomAccessStream *r, UINT64 pos, IBuffer *buffer, const void *src, ULONG count, ULONG *put) {
    IOutputStream *output = NULL;
    WriteOp *op = NULL;
    StreamBuffer *b = (StreamBuffer *)owner(buffer);
    CopyMemory(b->bytes, src, count);
    HRESULT hr = IBuffer_put_Length(buffer, count);
    if (SUCCEEDED(hr))
        hr = IRandomAccessStream_GetOutputStreamAt(r, pos, &output);
    if (SUCCEEDED(hr))
        hr = IOutputStream_WriteAsync(output, buffer, &op);
    if (SUCCEEDED(hr))
        hr = await_operation((IUnknown *)op, write_io);
    UINT32 result = 0;
    if (SUCCEEDED(hr))
        hr = op->lpVtbl->GetResults(op, &result);
    if (SUCCEEDED(hr)) {
        if (result > count)
            hr = E_UNEXPECTED;
        else
            *put = result;
    }
    if (op)
        op->lpVtbl->Release(op);
    if (output)
        IOutputStream_Release(output);
    return hr;
}
static HRESULT com_transfer(IStream *self, void *data, ULONG count, ULONG *out, IoKind kind) {
    if (out)
        *out = 0;
    if (count && !data)
        return STG_E_INVALIDPOINTER;
    IRandomAccessStream *r = NULL;
    HRESULT hr = acquire_random(self, &r);
    if (FAILED(hr))
        return hr;
    UINT64 pos = 0;
    boolean allowed = FALSE;
    hr = kind == read_io ? IRandomAccessStream_get_CanRead(r, &allowed) : IRandomAccessStream_get_CanWrite(r, &allowed);
    if (SUCCEEDED(hr) && !allowed)
        hr = STG_E_ACCESSDENIED;
    if (SUCCEEDED(hr))
        hr = IRandomAccessStream_get_Position(r, &pos);
    if (SUCCEEDED(hr) && count > UINT64_MAX - pos)
        hr = STG_E_INVALIDFUNCTION;
    IBuffer *buffer = NULL;
    UINT32 cap = count > 65536 ? 65536 : count;
    if (SUCCEEDED(hr) && count)
        hr = make_buffer(cap, &buffer);
    ULONG total = 0;
    while (SUCCEEDED(hr) && total < count) {
        ULONG n = count - total > cap ? cap : count - total, done = 0;
        BYTE *bytes = (BYTE *)data + total;
        hr = kind == read_io ? read_at(r, pos + total, buffer, bytes, n, &done)
                             : write_at(r, pos + total, buffer, bytes, n, &done);
        total += done;
        if (FAILED(hr) || done < n)
            break;
    }
    if (total) {
        HRESULT seek = IRandomAccessStream_Seek(r, pos + total);
        if (SUCCEEDED(hr))
            hr = seek;
    }
    if (out)
        *out = total;
    if (buffer)
        IBuffer_Release(buffer);
    release_random(self, r);
    if (SUCCEEDED(hr) && total < count)
        return kind == read_io ? S_FALSE : STG_E_MEDIUMFULL;
    return hr;
}
static HRESULT WINAPI com_read(IStream *self, void *dst, ULONG n, ULONG *got) {
    return com_transfer(self, dst, n, got, read_io);
}
static HRESULT WINAPI com_write(IStream *self, const void *src, ULONG n, ULONG *put) {
    return com_transfer(self, (void *)src, n, put, write_io);
}
static HRESULT WINAPI com_seek(IStream *self, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *out) {
    if (origin > STREAM_SEEK_END)
        return STG_E_INVALIDFUNCTION;
    IRandomAccessStream *r = NULL;
    HRESULT hr = acquire_random(self, &r);
    if (FAILED(hr))
        return hr;
    UINT64 base = 0, delta = (UINT64)move.QuadPart;
    if (origin == STREAM_SEEK_END)
        hr = IRandomAccessStream_get_Size(r, &base);
    if (origin == STREAM_SEEK_CUR)
        hr = IRandomAccessStream_get_Position(r, &base);
    if (SUCCEEDED(hr)) {
        if (origin != STREAM_SEEK_SET && (move.QuadPart < 0 ? 0 - delta > base : delta > UINT64_MAX - base))
            hr = STG_E_INVALIDFUNCTION;
        else
            hr = IRandomAccessStream_Seek(r, base + delta);
    }
    if (SUCCEEDED(hr) && out)
        out->QuadPart = base + delta;
    release_random(self, r);
    return hr;
}
static HRESULT WINAPI com_resize(IStream *self, ULARGE_INTEGER size) {
    IRandomAccessStream *r = NULL;
    HRESULT hr = acquire_random(self, &r);
    if (SUCCEEDED(hr)) {
        hr = IRandomAccessStream_put_Size(r, size.QuadPart);
        release_random(self, r);
    }
    return hr;
}
static HRESULT WINAPI com_copy(IStream *self, IStream *dst, ULARGE_INTEGER count, ULARGE_INTEGER *read,
                               ULARGE_INTEGER *written) {
    if (read)
        read->QuadPart = 0;
    if (written)
        written->QuadPart = 0;
    if (!dst)
        return STG_E_INVALIDPOINTER;
    if (!count.QuadPart)
        return S_OK;
    ULONG cap = count.QuadPart < 65536 ? (ULONG)count.QuadPart : 65536;
    BYTE *bytes = alloc_zero(cap);
    if (!bytes)
        return E_OUTOFMEMORY;
    UINT64 got = 0, put = 0;
    HRESULT hr = S_OK;
    while (got < count.QuadPart) {
        ULONG n = count.QuadPart - got < cap ? (ULONG)(count.QuadPart - got) : cap;
        ULONG nr = 0, nw = 0;
        hr = IStream_Read(self, bytes, n, &nr);
        got += nr;
        if (nr) {
            HRESULT write_hr = IStream_Write(dst, bytes, nr, &nw);
            if (nw > nr) {
                hr = E_UNEXPECTED;
                break;
            }
            put += nw;
            if (FAILED(write_hr)) {
                hr = write_hr;
                break;
            }
            if (nw < nr) {
                hr = STG_E_MEDIUMFULL;
                break;
            }
        }
        if (hr != S_OK || !nr)
            break;
    }
    if (read)
        read->QuadPart = got;
    if (written)
        written->QuadPart = put;
    dispose_memory(bytes);
    return hr;
}
static HRESULT WINAPI com_commit(IStream *self, DWORD flags) {
    if (flags & ~(STGC_OVERWRITE | STGC_ONLYIFCURRENT | STGC_DANGEROUSLYCOMMITMERELYTODISKCACHE | STGC_CONSOLIDATE))
        return STG_E_INVALIDFLAG;
    IRandomAccessStream *r = NULL;
    HRESULT hr = acquire_random(self, &r);
    if (FAILED(hr))
        return hr;
    boolean writable = FALSE, flushed = FALSE;
    hr = IRandomAccessStream_get_CanWrite(r, &writable);
    if (SUCCEEDED(hr) && writable) {
        IOutputStream *output = NULL;
        FlushOp *op = NULL;
        UINT64 pos;
        hr = IRandomAccessStream_get_Position(r, &pos);
        if (SUCCEEDED(hr))
            hr = IRandomAccessStream_GetOutputStreamAt(r, pos, &output);
        if (SUCCEEDED(hr))
            hr = IOutputStream_FlushAsync(output, &op);
        if (SUCCEEDED(hr))
            hr = await_operation((IUnknown *)op, flush_io);
        if (SUCCEEDED(hr))
            hr = op->lpVtbl->GetResults(op, &flushed);
        if (SUCCEEDED(hr) && !flushed)
            hr = STG_E_WRITEFAULT;
        if (op)
            op->lpVtbl->Release(op);
        if (output)
            IOutputStream_Release(output);
    }
    release_random(self, r);
    return hr;
}
/* WinRT 隨機存取介面沒有交易或區段鎖契約。 */
static HRESULT WINAPI com_revert(IStream *self) {
    (void)self;
    return STG_E_INVALIDFUNCTION;
}
static HRESULT WINAPI com_region(IStream *self, ULARGE_INTEGER offset, ULARGE_INTEGER length, DWORD type) {
    (void)self;
    (void)offset;
    (void)length;
    (void)type;
    return STG_E_INVALIDFUNCTION;
}
static HRESULT WINAPI com_stat(IStream *self, STATSTG *stat, DWORD flags) {
    if (!stat)
        return STG_E_INVALIDPOINTER;
    ZeroMemory(stat, sizeof(*stat));
    if (flags > STATFLAG_NOOPEN)
        return STG_E_INVALIDFLAG;
    IRandomAccessStream *r = NULL;
    HRESULT hr = acquire_random(self, &r);
    if (FAILED(hr))
        return hr;
    boolean readable = FALSE, writable = FALSE;
    hr = IRandomAccessStream_get_Size(r, &stat->cbSize.QuadPart);
    if (SUCCEEDED(hr))
        hr = IRandomAccessStream_get_CanRead(r, &readable);
    if (SUCCEEDED(hr))
        hr = IRandomAccessStream_get_CanWrite(r, &writable);
    if (SUCCEEDED(hr)) {
        stat->type = STGTY_STREAM;
        stat->grfMode = writable ? (readable ? STGM_READWRITE : STGM_WRITE) : STGM_READ;
    }
    release_random(self, r);
    return hr;
}
static HRESULT WINAPI com_clone(IStream *self, IStream **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    IRandomAccessStream *r = NULL, *clone = NULL;
    HRESULT hr = acquire_random(self, &r);
    if (FAILED(hr))
        return hr;
    UINT64 pos;
    hr = IRandomAccessStream_get_Position(r, &pos);
    if (SUCCEEDED(hr))
        hr = IRandomAccessStream_CloneStream(r, &clone);
    if (SUCCEEDED(hr))
        hr = IRandomAccessStream_Seek(clone, pos);
    if (SUCCEEDED(hr))
        hr = CreateStreamOverRandomAccessStream((IUnknown *)clone, &IID_IStream, (void **)out);
    if (clone)
        IRandomAccessStream_Release(clone);
    release_random(self, r);
    return hr;
}
static IStreamVtbl com_vt = {UNKNOWN_SLOTS(com), com_read,   com_write,  com_seek,   com_resize, com_copy,
                             com_commit,         com_revert, com_region, com_region, com_stat,   com_clone};
HRESULT WINAPI CreateStreamOverRandomAccessStream(IUnknown *source, REFIID iid, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!source || !iid)
        return E_INVALIDARG;
    IRandomAccessStream *r = NULL;
    HRESULT hr = IUnknown_QueryInterface(source, &stream_random, (void **)&r);
    if (FAILED(hr))
        return hr;
    ComStream *s = alloc_zero(sizeof(*s));
    if (!s) {
        IRandomAccessStream_Release(r);
        return E_OUTOFMEMORY;
    }
    static const Binding names[] = {{&IID_IStream, &com_vt}, {&IID_ISequentialStream, &com_vt}};
    init_object(&s->object, names, 2, 0, NULL, destroy_com_stream);
    hr = capture((IUnknown *)r, &s->random);
    IRandomAccessStream_Release(r);
    if (FAILED(hr)) {
        drop(&s->object);
        return hr;
    }
    return publish(&s->object, iid, out);
}
