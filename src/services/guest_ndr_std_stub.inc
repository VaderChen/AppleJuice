/* MIDL 產生的 stub 具有公開的 CStdStubBuffer 前綴。伺服器和 factory 都是客體 COM 介面。 */
static const CInterfaceStubHeader *stub_header(const IRpcStubBuffer *stub)
{
    return &CONTAINING_RECORD(stub->lpVtbl, CInterfaceStubVtbl, Vtbl)->header;
}

ULONG WINAPI CStdStubBuffer_AddRef(IRpcStubBuffer *stub)
{
    return (ULONG)InterlockedIncrement(&((CStdStubBuffer *)stub)->RefCount);
}

HRESULT WINAPI CStdStubBuffer_QueryInterface(IRpcStubBuffer *stub, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid || (!same_uuid(iid, &IID_IUnknown) && !same_uuid(iid, &IID_IRpcStubBuffer)))
        return E_NOINTERFACE;
    stub->lpVtbl->AddRef(stub);
    *out = stub;
    return S_OK;
}

ULONG WINAPI CStdStubBuffer_CountRefs(IRpcStubBuffer *stub)
{
    return (ULONG)__atomic_load_n(&((CStdStubBuffer *)stub)->RefCount, __ATOMIC_ACQUIRE);
}

IRpcStubBuffer *WINAPI CStdStubBuffer_IsIIDSupported(IRpcStubBuffer *stub, REFIID iid)
{
    return iid && same_uuid(stub_header(stub)->piid, iid) ? stub : NULL;
}

/* 除錯器向伺服器取得引用時，AddRef 可以重入 Disconnect。暫借舊連線的引用，
 * 在所有正在取得該介面的 AddRef 返回後再釋放。鎖內不呼叫客體物件方法。 */
typedef struct StubServerReader {
    struct StubServerReader *next;
    IUnknown *server;
    ULONG retired;
} StubServerReader;

static SRWLOCK stub_server_lock = SRWLOCK_INIT;
static StubServerReader *stub_server_readers;

static ULONG defer_server_releases(IUnknown *server, ULONG count)
{
    for (StubServerReader *r = stub_server_readers; r; r = r->next) {
        if (r->server == server) {
            r->retired += count;
            return 0;
        }
    }
    return count;
}

static void replace_stub_server(CStdStubBuffer *stub, IUnknown *server)
{
    AcquireSRWLockExclusive(&stub_server_lock);
    IUnknown *old = InterlockedExchangePointer((void *volatile *)&stub->pvServerObject, server);
    ULONG drop = old ? defer_server_releases(old, 1) : 0;
    ReleaseSRWLockExclusive(&stub_server_lock);
    if (drop) old->lpVtbl->Release(old);
}

HRESULT WINAPI CStdStubBuffer_Connect(IRpcStubBuffer *stub, IUnknown *server)
{
    if (!server) return E_POINTER;
    void *selected = NULL;
    HRESULT hr = server->lpVtbl->QueryInterface(server, stub_header(stub)->piid, &selected);
    replace_stub_server((CStdStubBuffer *)stub, selected);
    return hr;
}

void WINAPI CStdStubBuffer_Disconnect(IRpcStubBuffer *stub)
{
    replace_stub_server((CStdStubBuffer *)stub, NULL);
}

HRESULT WINAPI CStdStubBuffer_DebugServerQueryInterface(IRpcStubBuffer *stub, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    AcquireSRWLockExclusive(&stub_server_lock);
    IUnknown *server = ((CStdStubBuffer *)stub)->pvServerObject;
    if (!server) {
        ReleaseSRWLockExclusive(&stub_server_lock);
        return CO_E_OBJNOTCONNECTED;
    }
    StubServerReader reader = {.next = stub_server_readers, .server = server};
    stub_server_readers = &reader;
    ReleaseSRWLockExclusive(&stub_server_lock);

    server->lpVtbl->AddRef(server);
    AcquireSRWLockExclusive(&stub_server_lock);
    StubServerReader **link = &stub_server_readers;
    while (*link != &reader) link = &(*link)->next;
    *link = reader.next;
    ULONG drop = defer_server_releases(server, reader.retired);
    ReleaseSRWLockExclusive(&stub_server_lock);
    while (drop--) server->lpVtbl->Release(server);
    *out = server;
    return S_OK;
}

void WINAPI CStdStubBuffer_DebugServerRelease(IRpcStubBuffer *stub, void *server)
{
    (void)stub;
    IUnknown *object = server;
    if (object) object->lpVtbl->Release(object);
}

/* 委派介面的基底 stub 位於公開介面正前一槽，前端另有基底伺服器使用的 IUnknown。 */
typedef struct {
    IUnknown forwarding_server;
    IRpcStubBuffer *base;
    CStdStubBuffer stub;
} DelegatedStub;

_Static_assert(offsetof(DelegatedStub, stub) == offsetof(DelegatedStub, base) + sizeof(void *),
               "MIDL delegated stub layout");

void __RPC_STUB NdrStubForwardingFunction(IRpcStubBuffer *stub, IRpcChannelBuffer *channel,
                                           RPC_MESSAGE *message, DWORD *phase)
{
    (void)phase;
    IRpcStubBuffer *base;
    __builtin_memcpy(&base, (const void *)((uintptr_t)stub - sizeof(base)), sizeof(base));
    HRESULT hr = base->lpVtbl->Invoke(base, (RPCOLEMESSAGE *)message, channel);
    if (FAILED(hr)) fault((DWORD)hr);
}

static ULONG release_standard_stub(IRpcStubBuffer *stub, IPSFactoryBuffer *factory, BOOL delegated)
{
    CStdStubBuffer *object = (CStdStubBuffer *)stub;
    ULONG remaining = (ULONG)InterlockedDecrement(&object->RefCount);
    if (!remaining) {
        /* Disconnect 是獨立的生命週期事件。釋放 MIDL 包裝函式明確傳入的 factory。 */
        void *allocation = object;
        if (delegated) {
            DelegatedStub *aggregate = CONTAINING_RECORD(stub, DelegatedStub, stub);
            IRpcStubBuffer *base = aggregate->base;
            allocation = aggregate;
            base->lpVtbl->Release(base);
        }
        factory->lpVtbl->Release(factory);
        HeapFree(GetProcessHeap(), 0, allocation);
    }
    return remaining;
}

ULONG WINAPI NdrCStdStubBuffer_Release(IRpcStubBuffer *stub, IPSFactoryBuffer *factory)
{
    return release_standard_stub(stub, factory, FALSE);
}

ULONG WINAPI NdrCStdStubBuffer2_Release(IRpcStubBuffer *stub, IPSFactoryBuffer *factory)
{
    return release_standard_stub(stub, factory, TRUE);
}

HRESULT RPC_ENTRY NdrDllCanUnloadNow(CStdPSFactoryBuffer *factory)
{
    return __atomic_load_n(&factory->RefCount, __ATOMIC_ACQUIRE) ? S_FALSE : S_OK;
}
