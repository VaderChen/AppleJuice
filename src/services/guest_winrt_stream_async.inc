/* 非同步物件擁有一次傳輸的資源，直到工作完成。呼叫客體的 handler 時不持有狀態鎖。 */
typedef struct {
    Object object;
    SRWLOCK lock;
    IoKind kind;
    AsyncStatus status;
    HRESULT error;
    UINT32 id, count, transferred;
    BOOL closed, assigned, cancel, partial;
    Endpoint *endpoint;
    Storage *storage;
    UINT64 start;
    BYTE *bytes;
    ApartmentRef *buffer, *access, *progress, *done;
} Operation;
static volatile LONG operation_id;

static void destroy_operation(Object *o) {
    Operation *a = (Operation *)o;
    release_ref(a->progress);
    release_ref(a->done);
    release_ref(a->buffer);
    release_ref(a->access);
    release_storage(a->storage);
    if (a->endpoint)
        drop(&a->endpoint->object);
}
INSPECT_METHODS(ReadOp, reading)
INSPECT_METHODS(WriteOp, writing)
INSPECT_METHODS(FlushOp, flushing)
INSPECT_METHODS(IAsyncInfo, info)

typedef struct {
    Operation *op;
    AsyncStatus status;
    UINT32 bytes;
} Notice;
static HRESULT notify_done(IUnknown *u, void *arg) {
    Notice *n = arg;
    void *v = &n->op->object.view[0];
    switch (n->op->kind) {
    case read_io:
        return ((ReadDone *)u)->lpVtbl->Invoke((ReadDone *)u, v, n->status);
    case write_io:
        return ((WriteDone *)u)->lpVtbl->Invoke((WriteDone *)u, v, n->status);
    default:
        return ((FlushDone *)u)->lpVtbl->Invoke((FlushDone *)u, v, n->status);
    }
}
static HRESULT notify_progress(IUnknown *u, void *arg) {
    Notice *n = arg;
    void *v = &n->op->object.view[0];
    if (n->op->kind == read_io)
        return ((ReadProgress *)u)->lpVtbl->Invoke((ReadProgress *)u, v, n->bytes);
    return ((WriteProgress *)u)->lpVtbl->Invoke((WriteProgress *)u, v, n->bytes);
}
static HRESULT set_handler(Operation *a, BOOL completion, IUnknown *handler) {
    ApartmentRef *r = NULL, *old = NULL, *late = NULL;
    HRESULT hr = handler ? capture(handler, &r) : S_OK;
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&a->lock);
    Notice notice = {a, a->status, 0};
    if (a->closed)
        hr = RO_E_CLOSED;
    else if (completion && a->assigned)
        hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    else {
        ApartmentRef **slot = completion ? &a->done : &a->progress;
        old = *slot;
        *slot = r;
        r = NULL;
        if (completion) {
            a->assigned = TRUE;
            if (a->status != Started)
                late = hold_ref(*slot);
        }
    }
    ReleaseSRWLockExclusive(&a->lock);
    release_ref(old);
    release_ref(r);
    if (late) {
        retain(&a->object);
        with_ref(late, notify_done, &notice);
        release_ref(late);
        drop(&a->object);
    }
    return hr;
}
static HRESULT get_handler(Operation *a, BOOL completion, REFIID iid, void **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    AcquireSRWLockShared(&a->lock);
    HRESULT hr = a->closed ? RO_E_CLOSED : S_OK;
    ApartmentRef *r = hold_ref(completion ? a->done : a->progress);
    ReleaseSRWLockShared(&a->lock);
    if (SUCCEEDED(hr))
        hr = get_ref(r, iid, out);
    release_ref(r);
    return hr;
}
#define HANDLER_METHODS(T, p, H, tag, completion, iid)                                                                 \
    static HRESULT WINAPI p##_put_##tag(T *s, H *h) {                                                                  \
        return set_handler((Operation *)owner(s), completion, (IUnknown *)h);                                          \
    }                                                                                                                  \
    static HRESULT WINAPI p##_get_##tag(T *s, H **h) {                                                                 \
        return get_handler((Operation *)owner(s), completion, iid, (void **)h);                                        \
    }
HANDLER_METHODS(ReadOp, reading, ReadProgress, progress, FALSE, &stream_read_progress)
HANDLER_METHODS(ReadOp, reading, ReadDone, done, TRUE, &stream_read_done)
HANDLER_METHODS(WriteOp, writing, WriteProgress, progress, FALSE, &stream_write_progress)
HANDLER_METHODS(WriteOp, writing, WriteDone, done, TRUE, &stream_write_done)
HANDLER_METHODS(FlushOp, flushing, FlushDone, done, TRUE, &stream_flush_done)

static HRESULT result_status(Operation *a) {
    if (a->closed)
        return RO_E_CLOSED;
    if (a->status == Started)
        return E_ILLEGAL_METHOD_CALL;
    return a->error;
}
static HRESULT WINAPI reading_result(ReadOp *s, IBuffer **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    Operation *a = (Operation *)owner(s);
    AcquireSRWLockShared(&a->lock);
    HRESULT hr = result_status(a);
    ApartmentRef *b = SUCCEEDED(hr) ? hold_ref(a->buffer) : NULL;
    ReleaseSRWLockShared(&a->lock);
    if (b) {
        hr = get_ref(b, &stream_buffer, (void **)out);
        release_ref(b);
    }
    return hr;
}
static HRESULT scalar_result(Operation *a, UINT32 *out) {
    AcquireSRWLockShared(&a->lock);
    HRESULT hr = result_status(a);
    if (SUCCEEDED(hr))
        *out = a->transferred;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
static HRESULT WINAPI writing_result(WriteOp *s, UINT32 *out) {
    if (!out)
        return E_POINTER;
    *out = 0;
    return scalar_result((Operation *)owner(s), out);
}
static HRESULT WINAPI flushing_result(FlushOp *s, boolean *out) {
    if (!out)
        return E_POINTER;
    UINT32 ignored;
    HRESULT hr = scalar_result((Operation *)owner(s), &ignored);
    *out = SUCCEEDED(hr);
    return hr;
}
#define INFO_PROPERTY(type, method, field)                                                                             \
    static HRESULT WINAPI info_##method(IAsyncInfo *s, type *out) {                                                    \
        if (!out)                                                                                                      \
            return E_POINTER;                                                                                          \
        Operation *a = (Operation *)owner(s);                                                                          \
        AcquireSRWLockShared(&a->lock);                                                                                \
        HRESULT hr = a->closed ? RO_E_CLOSED : S_OK;                                                                   \
        if (SUCCEEDED(hr))                                                                                             \
            *out = a->field;                                                                                           \
        ReleaseSRWLockShared(&a->lock);                                                                                \
        return hr;                                                                                                     \
    }
INFO_PROPERTY(UINT32, id, id)
INFO_PROPERTY(AsyncStatus, status, status)
INFO_PROPERTY(HRESULT, error, error)
static HRESULT WINAPI info_cancel(IAsyncInfo *self) {
    Operation *a = (Operation *)owner(self);
    AcquireSRWLockExclusive(&a->lock);
    HRESULT hr = a->closed ? RO_E_CLOSED : S_OK;
    if (a->status == Started)
        a->cancel = TRUE;
    ReleaseSRWLockExclusive(&a->lock);
    return hr;
}
static HRESULT WINAPI info_close(IAsyncInfo *self) {
    Operation *a = (Operation *)owner(self);
    ApartmentRef *done = NULL, *progress = NULL, *buffer = NULL;
    AcquireSRWLockExclusive(&a->lock);
    HRESULT hr = a->status == Started ? E_ILLEGAL_METHOD_CALL : S_OK;
    if (SUCCEEDED(hr)) {
        a->closed = TRUE;
        done = a->done;
        a->done = NULL;
        progress = a->progress;
        a->progress = NULL;
        buffer = a->buffer;
        a->buffer = NULL;
    }
    ReleaseSRWLockExclusive(&a->lock);
    release_ref(done);
    release_ref(progress);
    release_ref(buffer);
    return hr;
}
static IAsyncInfoVtbl info_vt = {INSPECT_SLOTS(info), info_id, info_status, info_error, info_cancel, info_close};
#define PROGRESS_SLOTS(p) p##_put_progress, p##_get_progress
#define RESULT_SLOTS(p) p##_put_done, p##_get_done, p##_result
static IAsyncOperationWithProgress_IBuffer_UINT32Vtbl read_vt = {INSPECT_SLOTS(reading), PROGRESS_SLOTS(reading),
                                                                 RESULT_SLOTS(reading)};
static IAsyncOperationWithProgress_UINT32_UINT32Vtbl write_vt = {INSPECT_SLOTS(writing), PROGRESS_SLOTS(writing),
                                                                 RESULT_SLOTS(writing)};
static IAsyncOperation_booleanVtbl flush_vt = {INSPECT_SLOTS(flushing), RESULT_SLOTS(flushing)};
static HRESULT set_read_length(IUnknown *u, void *value) { return IBuffer_put_Length((IBuffer *)u, *(UINT32 *)value); }

static void run_io(Operation *a) {
    UINT32 total = 0;
    HRESULT hr = S_OK;
    IoRequest req = {.storage = a->storage, .kind = a->kind};
    for (;;) {
        AcquireSRWLockShared(&a->lock);
        BOOL cancel = a->cancel;
        ReleaseSRWLockShared(&a->lock);
        if (cancel) {
            hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            break;
        }
        if (a->kind == flush_io) {
            hr = storage_io(&req);
            break;
        }
        if (total == a->count)
            break;
        req.offset = a->start + total;
        req.bytes = a->bytes + total;
        req.count = a->count - total;
        if (req.count > 65536)
            req.count = 65536;
        req.transferred = 0;
        hr = storage_io(&req);
        if (req.transferred > req.count) {
            hr = E_UNEXPECTED;
            break;
        }
        total += req.transferred;
        if (req.transferred) {
            AcquireSRWLockShared(&a->lock);
            ApartmentRef *handler = hold_ref(a->progress);
            ReleaseSRWLockShared(&a->lock);
            if (handler) {
                Notice notice = {a, Started, total};
                with_ref(handler, notify_progress, &notice);
                release_ref(handler);
            }
        }
        if (FAILED(hr))
            break;
        if (a->kind == write_io && req.transferred != req.count) {
            hr = STG_E_MEDIUMFULL;
            break;
        }
        if (a->kind == read_io && (hr == S_FALSE || !req.transferred || a->partial))
            break;
    }
    if (a->kind == read_io) {
        HRESULT length_hr = with_ref(a->buffer, set_read_length, &total);
        if (SUCCEEDED(hr))
            hr = length_hr;
    }
    Endpoint *e = a->endpoint;
    AcquireSRWLockExclusive(&e->lock);
    e->position = a->start + total;
    e->busy = FALSE;
    ReleaseSRWLockExclusive(&e->lock);
    /* GetResults 保留讀取的 IBuffer，其餘資料資源在通知前即可釋放。 */
    release_ref(a->access);
    a->access = NULL;
    if (a->kind != read_io) {
        release_ref(a->buffer);
        a->buffer = NULL;
    }
    release_storage(a->storage);
    a->storage = NULL;
    drop(&e->object);
    a->endpoint = NULL;
    AcquireSRWLockExclusive(&a->lock);
    if (a->cancel && SUCCEEDED(hr))
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    a->error = FAILED(hr) ? hr : S_OK;
    a->transferred = total;
    a->status = hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? Canceled : FAILED(hr) ? Error : Completed;
    Notice notice = {a, a->status, total};
    ApartmentRef *done = hold_ref(a->done);
    ReleaseSRWLockExclusive(&a->lock);
    if (done) {
        with_ref(done, notify_done, &notice);
        release_ref(done);
    }
}
static DWORD WINAPI operation_worker(void *data) {
    Operation *a = data;
    HRESULT init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    run_io(a);
    drop(&a->object);
    if (SUCCEEDED(init))
        CoUninitialize();
    return 0;
}
static BOOL transferable(ApartmentRef *r) { return !r || r->agile || r->context; }
static HRESULT prepare_buffer(Operation *a, IBuffer *buffer, UINT32 requested) {
    UINT32 cap, length;
    HRESULT hr = IBuffer_get_Capacity(buffer, &cap);
    if (FAILED(hr))
        return hr;
    if (a->kind == read_io)
        length = requested;
    else {
        hr = IBuffer_get_Length(buffer, &length);
        if (FAILED(hr))
            return hr;
    }
    if (length > cap)
        return E_INVALIDARG;
    a->count = length;
    hr = capture((IUnknown *)buffer, &a->buffer);
    if (FAILED(hr) || !length)
        return hr;
    IBufferByteAccess *access = NULL;
    hr = IBuffer_QueryInterface(buffer, &stream_byte_access, (void **)&access);
    if (SUCCEEDED(hr)) {
        hr = IBufferByteAccess_Buffer(access, &a->bytes);
        if (SUCCEEDED(hr))
            hr = a->bytes ? capture((IUnknown *)access, &a->access) : E_POINTER;
        IBufferByteAccess_Release(access);
    }
    return hr;
}
static HRESULT start_operation(Endpoint *e, IoKind kind, IBuffer *buffer, UINT32 count, BOOL partial, void **out) {
    static const Binding read[] = {{&stream_read_operation, &read_vt}, {&stream_info, &info_vt}};
    static const Binding write[] = {{&stream_write_operation, &write_vt}, {&stream_info, &info_vt}};
    static const Binding flush[] = {{&stream_flush_operation, &flush_vt}, {&stream_info, &info_vt}};
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!buffer && kind != flush_io)
        return E_POINTER;
    Operation *a = alloc_zero(sizeof(*a));
    if (!a)
        return E_OUTOFMEMORY;
    init_object(&a->object,
                kind == read_io    ? read
                : kind == write_io ? write
                                   : flush,
                2, 2, L"Windows.Foundation.AsyncOperation", destroy_operation);
    a->kind = kind;
    a->partial = partial;
    a->id = (UINT32)InterlockedIncrement(&operation_id);
    HRESULT hr = buffer ? prepare_buffer(a, buffer, count) : S_OK;
    if (FAILED(hr)) {
        drop(&a->object);
        return hr;
    }
    AcquireSRWLockExclusive(&e->lock);
    if (!e->storage)
        hr = RO_E_CLOSED;
    else if (e->busy)
        hr = E_ILLEGAL_METHOD_CALL;
    else if (!(kind == read_io ? e->storage->readable : e->storage->writable))
        hr = E_ACCESSDENIED;
    else if (a->count > UINT64_MAX - e->position)
        hr = E_BOUNDS;
    else {
        e->busy = TRUE;
        a->start = e->position;
        a->storage = hold_storage(e->storage);
        a->endpoint = e;
        retain(&e->object);
    }
    ReleaseSRWLockExclusive(&e->lock);
    if (FAILED(hr)) {
        drop(&a->object);
        return hr;
    }
    retain(&a->object);
    if (transferable(io_target(a->storage, kind)) && transferable(a->buffer) && transferable(a->access) &&
        QueueUserWorkItem(operation_worker, a, WT_EXECUTEDEFAULT)) {
        *out = &a->object.view[0];
        return S_OK;
    }
    /* 無 COM context 的呼叫者仍可在取得介面的執行緒上完成傳輸。 */
    run_io(a);
    drop(&a->object);
    *out = &a->object.view[0];
    return S_OK;
}
static HRESULT WINAPI input_read(IInputStream *self, IBuffer *buf, UINT32 count, InputStreamOptions options,
                                 ReadOp **out) {
    if (!out)
        return E_POINTER;
    *out = NULL;
    if ((unsigned)options & ~(unsigned)(InputStreamOptions_Partial | InputStreamOptions_ReadAhead))
        return E_INVALIDARG;
    return start_operation((Endpoint *)owner(self), read_io, buf, count, (options & InputStreamOptions_Partial) != 0,
                           (void **)out);
}
static HRESULT WINAPI output_write(IOutputStream *self, IBuffer *buf, WriteOp **out) {
    return start_operation((Endpoint *)owner(self), write_io, buf, 0, FALSE, (void **)out);
}
static HRESULT WINAPI output_flush(IOutputStream *self, FlushOp **out) {
    return start_operation((Endpoint *)owner(self), flush_io, NULL, 0, FALSE, (void **)out);
}
