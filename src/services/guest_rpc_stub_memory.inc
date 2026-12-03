/* TLS 保存目前的配置環境。控制代碼可傳給其他客體執行緒，也可暫存後切回。 */
#include <stdlib.h>
#include <stdatomic.h>

typedef struct SmNode {
    struct SmNode *next;
    void *address;
} SmNode;

typedef struct {
    RPC_CLIENT_ALLOC *allocate;
    RPC_CLIENT_FREE *release;
} SmPair;

typedef struct SmScope {
    struct SmScope *next;
    uintptr_t id, previous;
    DWORD owner;
    BOOL managed;
    SmPair client, saved;
    PMIDL_STUB_MESSAGE message;
    SmNode *active, *retired;
} SmScope;

static SRWLOCK sm_lock = SRWLOCK_INIT;
static INIT_ONCE sm_once = INIT_ONCE_STATIC_INIT;
static _Atomic(DWORD) sm_slot = TLS_OUT_OF_INDEXES;
static uintptr_t sm_last_id;
static SmScope *sm_scopes;

static BOOL CALLBACK sm_init(PINIT_ONCE once, void *argument, void **context)
{
    (void)once; (void)argument; (void)context;
    sm_slot = TlsAlloc();
    return sm_slot != TLS_OUT_OF_INDEXES;
}

/* 一律在 sm_lock 內查詢。ID 不受宿主或客體堆積重用位址的影響。 */
static SmScope *sm_find(uintptr_t id)
{
    if (id) for (SmScope *s = sm_scopes; s; s = s->next) if (s->id == id) return s;
    return NULL;
}

static uintptr_t sm_current(void)
{
    DWORD slot = atomic_load_explicit(&sm_slot, memory_order_acquire);
    return slot == TLS_OUT_OF_INDEXES ? 0 : (uintptr_t)TlsGetValue(slot);
}

static RPC_STATUS sm_open(BOOL managed, PMIDL_STUB_MESSAGE message)
{
    if (!InitOnceExecuteOnce(&sm_once, sm_init, NULL, NULL)) return RPC_S_OUT_OF_MEMORY;
    SmScope *s = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*s));
    if (!s) return RPC_S_OUT_OF_MEMORY;
    s->owner = GetCurrentThreadId();
    s->managed = managed;
    s->previous = sm_current();
    s->client = managed ? (SmPair){RpcSsAllocate,RpcSsFree} :
                          (SmPair){NdrRpcSsDefaultAllocate,NdrRpcSsDefaultFree};
    s->message = message;
    if (message) s->saved = (SmPair){message->pfnAllocate,message->pfnFree};
    AcquireSRWLockExclusive(&sm_lock);
    do { ++sm_last_id; } while (!sm_last_id || sm_find(sm_last_id));
    s->id = sm_last_id;
    if (!TlsSetValue(sm_slot, (void *)s->id)) {
        ReleaseSRWLockExclusive(&sm_lock);
        HeapFree(GetProcessHeap(), 0, s);
        return RPC_S_OUT_OF_MEMORY;
    }
    s->next = sm_scopes;
    sm_scopes = s;
    if (message) { message->pfnAllocate = RpcSsAllocate; message->pfnFree = RpcSsFree; }
    ReleaseSRWLockExclusive(&sm_lock);
    return RPC_S_OK;
}

static void sm_dispose(SmScope *s)
{
    HANDLE heap = GetProcessHeap();
    SmNode *lists[2] = {s->active,s->retired};
    for (unsigned i = 0; i < 2; ++i) {
        SmNode *node = lists[i];
        while (node) {
            SmNode *next = node->next;
            HeapFree(heap, 0, node->address);
            HeapFree(heap, 0, node);
            node = next;
        }
    }
    HeapFree(heap, 0, s);
}

static RPC_STATUS sm_close(PMIDL_STUB_MESSAGE message)
{
    uintptr_t id = sm_current();
    AcquireSRWLockExclusive(&sm_lock);
    SmScope **link = &sm_scopes;
    while (*link && (*link)->id != id) link = &(*link)->next;
    SmScope *s = *link;
    if (!s || (message && s->message != message)) {
        ReleaseSRWLockExclusive(&sm_lock);
        return message ? RPC_S_INVALID_ARG : RPC_S_OK;
    }
    uintptr_t previous = s->owner == GetCurrentThreadId() ? s->previous : 0;
    if (!TlsSetValue(sm_slot, (void *)previous)) {
        ReleaseSRWLockExclusive(&sm_lock);
        return RPC_S_OUT_OF_MEMORY;
    }
    *link = s->next;
    if (message) { message->pfnAllocate = s->saved.allocate; message->pfnFree = s->saved.release; }
    ReleaseSRWLockExclusive(&sm_lock);
    sm_dispose(s);
    return RPC_S_OK;
}

BOOL WINAPI RpcMemoryModuleEntry(HINSTANCE instance, DWORD reason, void *reserved)
{
    (void)instance;
    if ((reason != DLL_THREAD_DETACH && (reason != DLL_PROCESS_DETACH || reserved)) ||
        sm_slot == TLS_OUT_OF_INDEXES) return TRUE;
    DWORD tid = GetCurrentThreadId();
    SmScope *drop = NULL;
    AcquireSRWLockExclusive(&sm_lock);
    SmScope **link = &sm_scopes;
    while (*link) {
        SmScope *s = *link;
        if (reason == DLL_PROCESS_DETACH || s->owner == tid) {
            *link = s->next; s->next = drop; drop = s;
        } else link = &s->next;
    }
    ReleaseSRWLockExclusive(&sm_lock);
    while (drop) { SmScope *next = drop->next; sm_dispose(drop); drop = next; }
    if (reason == DLL_PROCESS_DETACH) { TlsFree(sm_slot); sm_slot = TLS_OUT_OF_INDEXES; }
    return TRUE;
}

RPC_STATUS RPC_ENTRY RpcSmEnableAllocate(void) { return sm_open(TRUE,NULL); }
RPC_STATUS RPC_ENTRY RpcSmDisableAllocate(void) { return sm_close(NULL); }

void *RPC_ENTRY RpcSmAllocate(size_t size, RPC_STATUS *status)
{
    if (!status) return NULL;
    uintptr_t id = sm_current();
    HANDLE heap = GetProcessHeap();
    void *data = NULL;
    AcquireSRWLockExclusive(&sm_lock);
    SmScope *s = sm_find(id);
    if (s && s->managed) {
        *status = RPC_S_OUT_OF_MEMORY;
        if (size <= SIZE_MAX - MEMORY_ALLOCATION_ALIGNMENT) {
            SmNode *node = HeapAlloc(heap, 0, sizeof(*node));
            if (node) {
                data = HeapAlloc(heap, 0, size ? size : 1);
                if (data) {
                    node->address = data; node->next = s->active;
                    s->active = node;
                    *status = RPC_S_OK;
                } else HeapFree(heap, 0, node);
            }
        }
    } else *status = RPC_S_INVALID_ARG;
    ReleaseSRWLockExclusive(&sm_lock);
    return data;
}

RPC_STATUS RPC_ENTRY RpcSmFree(void *address)
{
    if (!address) return RPC_S_OK;
    uintptr_t id = sm_current();
    RPC_STATUS status = RPC_S_INVALID_ARG;
    AcquireSRWLockExclusive(&sm_lock);
    SmScope *s = sm_find(id);
    if (s) {
        SmNode **link = &s->active;
        while (*link && (*link)->address != address) link = &(*link)->next;
        if (*link) {
            SmNode *node = *link;
            *link = node->next;
            node->next = s->retired;
            s->retired = node;
            status = RPC_S_OK;
        }
    }
    ReleaseSRWLockExclusive(&sm_lock);
    return status;
}

RPC_SS_THREAD_HANDLE RPC_ENTRY RpcSmGetThreadHandle(RPC_STATUS *status)
{
    if (!status) return NULL;
    uintptr_t id = sm_current();
    AcquireSRWLockShared(&sm_lock);
    BOOL found = sm_find(id) != NULL;
    ReleaseSRWLockShared(&sm_lock);
    *status = RPC_S_OK;
    return found ? (void *)id : NULL;
}

RPC_STATUS RPC_ENTRY RpcSmSetThreadHandle(RPC_SS_THREAD_HANDLE handle)
{
    if (!handle && sm_slot == TLS_OUT_OF_INDEXES) return RPC_S_OK;
    AcquireSRWLockShared(&sm_lock);
    RPC_STATUS status = RPC_S_INVALID_ARG;
    if (!handle || sm_find((uintptr_t)handle))
        status = TlsSetValue(sm_slot, handle) ? RPC_S_OK : RPC_S_OUT_OF_MEMORY;
    ReleaseSRWLockShared(&sm_lock);
    return status;
}

/* 在鎖內複製成對的回呼，離開鎖後才呼叫應用程式；回呼可重入或更換配置器。 */
static SmPair sm_client_pair(void)
{
    uintptr_t id = sm_current();
    AcquireSRWLockShared(&sm_lock);
    SmScope *s = sm_find(id);
    SmPair pair = s ? s->client : (SmPair){NdrRpcSsDefaultAllocate,NdrRpcSsDefaultFree};
    ReleaseSRWLockShared(&sm_lock);
    return pair;
}

static RPC_STATUS sm_swap(SmPair next, SmPair *previous)
{
    if (!next.allocate || !next.release) return RPC_S_INVALID_ARG;
    for (;;) {
        uintptr_t id = sm_current();
        AcquireSRWLockExclusive(&sm_lock);
        SmScope *s = sm_find(id);
        if (s) {
            if (previous) *previous = s->client;
            s->client = next;
            ReleaseSRWLockExclusive(&sm_lock);
            return RPC_S_OK;
        }
        ReleaseSRWLockExclusive(&sm_lock);
        RPC_STATUS status = sm_open(FALSE,NULL);
        if (status) return status;
    }
}

RPC_STATUS RPC_ENTRY RpcSmSetClientAllocFree(RPC_CLIENT_ALLOC *allocate, RPC_CLIENT_FREE *release)
{
    return sm_swap((SmPair){allocate,release},NULL);
}

RPC_STATUS RPC_ENTRY RpcSmSwapClientAllocFree(RPC_CLIENT_ALLOC *allocate, RPC_CLIENT_FREE *release,
                                              RPC_CLIENT_ALLOC **old_alloc, RPC_CLIENT_FREE **old_free)
{
    if (!old_alloc || !old_free) return RPC_S_INVALID_ARG;
    SmPair old;
    RPC_STATUS status = sm_swap((SmPair){allocate,release},&old);
    if (!status) { *old_alloc = old.allocate; *old_free = old.release; }
    return status;
}

RPC_STATUS RPC_ENTRY RpcSmClientFree(void *address)
{
    if (!address) return RPC_S_OK;
    SmPair pair = sm_client_pair();
    if (pair.release == RpcSsFree) return RpcSmFree(address);
    pair.release(address);
    return RPC_S_OK;
}

static void sm_raise(RPC_STATUS status) { if (status) fault((DWORD)status); }

void *RPC_ENTRY RpcSsAllocate(size_t size)
{
    RPC_STATUS status;
    void *data = RpcSmAllocate(size,&status);
    sm_raise(status);
    return data;
}
void RPC_ENTRY RpcSsEnableAllocate(void) { sm_raise(RpcSmEnableAllocate()); }
void RPC_ENTRY RpcSsDisableAllocate(void) { sm_raise(RpcSmDisableAllocate()); }
void RPC_ENTRY RpcSsFree(void *data) { sm_raise(RpcSmFree(data)); }
RPC_SS_THREAD_HANDLE RPC_ENTRY RpcSsGetThreadHandle(void)
{
    RPC_STATUS status;
    return RpcSmGetThreadHandle(&status);
}
void RPC_ENTRY RpcSsSetThreadHandle(RPC_SS_THREAD_HANDLE id) { sm_raise(RpcSmSetThreadHandle(id)); }
void RPC_ENTRY RpcSsSetClientAllocFree(RPC_CLIENT_ALLOC *allocate, RPC_CLIENT_FREE *release)
{
    sm_raise(RpcSmSetClientAllocFree(allocate,release));
}
void RPC_ENTRY RpcSsSwapClientAllocFree(RPC_CLIENT_ALLOC *allocate, RPC_CLIENT_FREE *release,
                                        RPC_CLIENT_ALLOC **old_alloc, RPC_CLIENT_FREE **old_free)
{
    sm_raise(RpcSmSwapClientAllocFree(allocate,release,old_alloc,old_free));
}

void *RPC_ENTRY NdrRpcSsDefaultAllocate(size_t size) { return malloc(size); }
void RPC_ENTRY NdrRpcSsDefaultFree(void *data) { free(data); }
void *RPC_ENTRY NdrRpcSmClientAllocate(size_t size) { return sm_client_pair().allocate(size); }
void RPC_ENTRY NdrRpcSmClientFree(void *data) { sm_raise(RpcSmClientFree(data)); }

void RPC_ENTRY NdrRpcSmSetClientToOsf(PMIDL_STUB_MESSAGE msg)
{
    if (!msg) { fault(RPC_S_INVALID_ARG); return; }
    msg->pfnAllocate = NdrRpcSmClientAllocate; msg->pfnFree = NdrRpcSmClientFree;
}
void RPC_ENTRY NdrRpcSsEnableAllocate(PMIDL_STUB_MESSAGE msg)
{
    sm_raise(msg ? sm_open(TRUE,msg) : RPC_S_INVALID_ARG);
}
void RPC_ENTRY NdrRpcSsDisableAllocate(PMIDL_STUB_MESSAGE msg)
{
    sm_raise(msg ? sm_close(msg) : RPC_S_INVALID_ARG);
}
