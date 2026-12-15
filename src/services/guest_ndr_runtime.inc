/* RPC 傳輸、存根初始化、內容控制代碼與資料表示轉換。傳輸入口委派給 rpcrt4 的 I_Rpc* 訊息層
 * （宿主實作；沙箱沒有可連線的 RPC 伺服器，送出階段回報與 NdrClientCall2 相同的狀態）。 */

typedef struct {
    RPC_STATUS (RPC_ENTRY *get_buffer)(RPC_MESSAGE *);
    RPC_STATUS (RPC_ENTRY *send_receive)(RPC_MESSAGE *);
    RPC_STATUS (RPC_ENTRY *free_buffer)(RPC_MESSAGE *);
    RPC_STATUS (RPC_ENTRY *receive)(RPC_MESSAGE *, unsigned int);
    RPC_STATUS (RPC_ENTRY *binding_copy)(RPC_BINDING_HANDLE, RPC_BINDING_HANDLE *);
    RPC_STATUS (RPC_ENTRY *binding_free)(RPC_BINDING_HANDLE *);
    RPC_STATUS (RPC_ENTRY *uuid_create)(UUID *);
    RPC_STATUS (RPC_ENTRY *send)(RPC_MESSAGE *);
    RPC_BINDING_HANDLE (RPC_ENTRY *current_call)(void);
} RpcEntries;

static RpcEntries rpc_entries;
static INIT_ONCE rpc_once = INIT_ONCE_STATIC_INIT;

/* 本 DLL 經 rpcrt4 的轉送載入，rpcrt4 一定已在程序內；不建立靜態相依以免循環。 */
static BOOL CALLBACK load_rpc(PINIT_ONCE once, void *argument, void **context)
{
    (void)once; (void)argument; (void)context;
    HMODULE rpc = GetModuleHandleW(L"rpcrt4.dll");
    if (!rpc) rpc = LoadLibraryW(L"rpcrt4.dll");
    if (!rpc) return FALSE;
    rpc_entries.get_buffer = module_proc(rpc, "I_RpcGetBuffer");
    rpc_entries.send_receive = module_proc(rpc, "I_RpcSendReceive");
    rpc_entries.free_buffer = module_proc(rpc, "I_RpcFreeBuffer");
    rpc_entries.receive = module_proc(rpc, "I_RpcReceive");
    rpc_entries.binding_copy = module_proc(rpc, "RpcBindingCopy");
    rpc_entries.binding_free = module_proc(rpc, "RpcBindingFree");
    rpc_entries.uuid_create = module_proc(rpc, "UuidCreate");
    rpc_entries.send = module_proc(rpc, "I_RpcSend");
    rpc_entries.current_call = module_proc(rpc, "I_RpcGetCurrentCallHandle");
    return rpc_entries.get_buffer && rpc_entries.send_receive && rpc_entries.free_buffer && rpc_entries.receive &&
           rpc_entries.binding_copy && rpc_entries.binding_free && rpc_entries.uuid_create && rpc_entries.send &&
           rpc_entries.current_call;
}

static const RpcEntries *rpc(void)
{
    if (!InitOnceExecuteOnce(&rpc_once, load_rpc, NULL, NULL)) { fault(RPC_S_INTERNAL_ERROR); return NULL; }
    return &rpc_entries;
}

static void check_status(RPC_STATUS status)
{
    if (status != RPC_S_OK) fault((DWORD)status);
}

/* ---- 傳輸 ---- */

unsigned char *RPC_ENTRY NdrGetBuffer(PMIDL_STUB_MESSAGE s, ULONG length, RPC_BINDING_HANDLE handle)
{
    if (!s || !s->RpcMsg) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    const RpcEntries *r = rpc();
    s->RpcMsg->Handle = s->SavedHandle = handle;
    s->RpcMsg->BufferLength = length;
    check_status(r->get_buffer(s->RpcMsg));
    s->fBufferValid = TRUE;
    if (s->RpcMsg->BufferLength < length) { fault(RPC_X_INVALID_BUFFER); return NULL; }
    s->BufferLength = length;
    set_wire_buffer(s, length);
    return s->Buffer;
}

/* 自動控制代碼需要名稱服務（locator）；沙箱沒有名稱服務。已有 binding 時與 NdrGetBuffer 相同。 */
unsigned char *RPC_ENTRY NdrNsGetBuffer(PMIDL_STUB_MESSAGE s, ULONG length, RPC_BINDING_HANDLE handle)
{
    if (!handle) { fault(RPC_S_NAME_SERVICE_UNAVAILABLE); return NULL; }
    return NdrGetBuffer(s, length, handle);
}

unsigned char *RPC_ENTRY NdrSendReceive(PMIDL_STUB_MESSAGE s, unsigned char *end)
{
    if (!s || !s->RpcMsg) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    RPC_MESSAGE *message = s->RpcMsg;
    uintptr_t base = (uintptr_t)message->Buffer, cursor = (uintptr_t)end;
    if (!s->fBufferValid || cursor < base || cursor - base > message->BufferLength) {
        fault(RPC_X_INVALID_BUFFER); return NULL;
    }
    message->BufferLength = (ULONG)(cursor - base);
    RPC_STATUS status = rpc()->send_receive(message);
    if (status != RPC_S_OK) {
        /* 失敗時執行階段已回收輸入緩衝區。 */
        s->fBufferValid = FALSE;
        fault((DWORD)status);
        return NULL;
    }
    s->BufferLength = message->BufferLength;
    set_wire_buffer(s, message->BufferLength);
    return NULL;
}

unsigned char *RPC_ENTRY NdrNsSendReceive(PMIDL_STUB_MESSAGE s, unsigned char *end, RPC_BINDING_HANDLE *handle)
{
    NdrSendReceive(s, end);
    if (handle) *handle = s->RpcMsg->Handle;
    return NULL;
}

void RPC_ENTRY NdrFreeBuffer(PMIDL_STUB_MESSAGE s)
{
    if (!s || !s->RpcMsg || !s->fBufferValid) return;
    s->fBufferValid = FALSE;
    (void)rpc()->free_buffer(s->RpcMsg);
}

/* ---- 初始化 ---- */

void RPC_ENTRY NdrClientInitialize(RPC_MESSAGE *message, MIDL_STUB_MESSAGE *s, PMIDL_STUB_DESC desc, unsigned procedure)
{
    NdrClientInitializeNew(message, s, desc, procedure);
}

unsigned char *RPC_ENTRY NdrServerInitialize(RPC_MESSAGE *message, MIDL_STUB_MESSAGE *s, PMIDL_STUB_DESC desc)
{
    return NdrServerInitializeNew(message, s, desc);
}

unsigned char *RPC_ENTRY NdrServerInitializeUnmarshall(PMIDL_STUB_MESSAGE s, PMIDL_STUB_DESC desc, RPC_MESSAGE *message)
{
    return NdrServerInitializeNew(message, s, desc);
}

/* 管道呼叫的輸入可能只到一部分：先收齊 MIDL 指定的最小長度再解析。 */
void RPC_ENTRY NdrServerInitializePartial(RPC_MESSAGE *message, MIDL_STUB_MESSAGE *s, PMIDL_STUB_DESC desc,
                                          ULONG requested)
{
    if (!(message->RpcFlags & RPC_BUFFER_COMPLETE) && message->BufferLength < requested) {
        message->RpcFlags |= RPC_BUFFER_EXTRA;
        check_status(rpc()->receive(message, requested - message->BufferLength));
    }
    NdrServerInitializeNew(message, s, desc);
}

/* 依已計算的 BufferLength 向執行階段取得伺服器回覆緩衝區。 */
void RPC_ENTRY NdrServerInitializeMarshall(RPC_MESSAGE *message, MIDL_STUB_MESSAGE *s)
{
    if (!message || !s) { fault(RPC_X_BAD_STUB_DATA); return; }
    message->BufferLength = s->BufferLength;
    check_status(rpc()->get_buffer(message));
    s->fBufferValid = TRUE;
    if (message->BufferLength < s->BufferLength) { fault(RPC_X_INVALID_BUFFER); return; }
    set_wire_buffer(s, s->BufferLength);
}

/* DCOM 5.7（Windows XP 以後的 ORPC 版本）。 */
RPC_STATUS RPC_ENTRY NdrGetDcomProtocolVersion(PMIDL_STUB_MESSAGE s, RPC_VERSION *version)
{
    (void)s;
    if (!version) return RPC_S_INVALID_ARG;
    version->MajorVersion = 5;
    version->MinorVersion = 7;
    return RPC_S_OK;
}

/* ---- [partial_ignore]：只傳送指標是否為 NULL，伺服器自行配置 [out] 的接收區 ---- */

void RPC_ENTRY NdrPartialIgnoreClientBufferSize(PMIDL_STUB_MESSAGE s, void *memory)
{
    (void)memory;
    if (!s) { fault(RPC_X_BAD_STUB_DATA); return; }
    wire_take(s, NDR_SIZE, 4, 4);
}

void RPC_ENTRY NdrPartialIgnoreClientMarshall(PMIDL_STUB_MESSAGE s, void *memory)
{
    if (!s) { fault(RPC_X_BAD_STUB_DATA); return; }
    wire_put_ulong(s, NDR_MARSHALL, memory != NULL);
}

/* 線上旗標非零時留下非 NULL 標記，由 NdrPartialIgnoreServerInitialize 換成實際配置。 */
void RPC_ENTRY NdrPartialIgnoreServerUnmarshall(PMIDL_STUB_MESSAGE s, void **memory)
{
    if (!s || !memory) { fault(RPC_X_BAD_STUB_DATA); return; }
    ULONG present = wire_get_ulong(s, NDR_UNMARSHALL);
    if (present > 1) { fault(RPC_X_BAD_STUB_DATA); return; }
    *memory = present ? (void *)(ULONG_PTR)1 : NULL;
}

void RPC_ENTRY NdrPartialIgnoreServerInitialize(PMIDL_STUB_MESSAGE s, void **memory, PFORMAT_STRING f)
{
    if (!s || !memory || !f) { fault(RPC_X_BAD_STUB_DATA); return; }
    if (!*memory) return;
    PFORMAT_STRING target = f[0] >= FC_RP && f[0] <= FC_FP ? pointee_format(f) : f;
    *memory = allocate_zeroed(s, fixed_size(s, target));
}

/* ---- 內容控制代碼（線上 20 位元組：屬性與 UUID） ---- */

enum { context_wire_bytes = 20, client_context_magic = 0x58544343u /* "CCTX" */,
       server_context_magic = 0x58544353u /* "SCTX" */ };

typedef struct {
    ULONG magic;
    RPC_BINDING_HANDLE binding;
    ULONG attributes;
    GUID uuid;
} ClientContext;

static void read_context_wire(const BYTE *p, ULONG representation, ULONG *attributes, GUID *uuid)
{
    BYTE wire[context_wire_bytes];
    __builtin_memcpy(wire, p, sizeof(wire));
    if ((representation & 0xf0) != NDR_LITTLE_ENDIAN) {
        byte_swap(wire, 4);
        byte_swap(wire + 4, 4);
        byte_swap(wire + 8, 2);
        byte_swap(wire + 10, 2);
    }
    *attributes = load_u32(wire);
    __builtin_memcpy(uuid, wire + 4, sizeof(*uuid));
}

static void write_context_wire(BYTE *p, ULONG attributes, const GUID *uuid)
{
    store_u32(p, attributes);
    __builtin_memcpy(p + 4, uuid, sizeof(*uuid));
}

static BOOL uuid_zero(const GUID *uuid)
{
    static const GUID zero;
    return __builtin_memcmp(uuid, &zero, sizeof(zero)) == 0;
}

static ClientContext *client_context(NDR_CCONTEXT context)
{
    ClientContext *c = context;
    if (!c) { fault(RPC_X_SS_IN_NULL_CONTEXT); return NULL; }
    if (c->magic != client_context_magic) { fault(RPC_X_SS_CONTEXT_MISMATCH); return NULL; }
    return c;
}

RPC_BINDING_HANDLE RPC_ENTRY NDRCContextBinding(NDR_CCONTEXT context)
{
    return client_context(context)->binding;
}

void RPC_ENTRY NDRCContextMarshall(NDR_CCONTEXT context, void *buffer)
{
    static const GUID zero;
    if (!buffer) { fault(RPC_X_BAD_STUB_DATA); return; }
    if (!context) { write_context_wire(buffer, 0, &zero); return; }
    ClientContext *c = client_context(context);
    write_context_wire(buffer, c->attributes, &c->uuid);
}

static void free_client_context(ClientContext *c)
{
    c->magic = 0;
    if (c->binding) (void)rpc()->binding_free(&c->binding);
    HeapFree(GetProcessHeap(), 0, c);
}

/* 伺服器傳回全零 UUID 表示關閉；相同控制代碼沿用原物件（呼叫端可能保存同一指標）。 */
void RPC_ENTRY NDRCContextUnmarshall(NDR_CCONTEXT *context, RPC_BINDING_HANDLE binding, void *buffer,
                                     ULONG representation)
{
    if (!context || !buffer) { fault(RPC_X_BAD_STUB_DATA); return; }
    ULONG attributes;
    GUID uuid;
    read_context_wire(buffer, representation, &attributes, &uuid);
    ClientContext *c = *context;
    if (c && c->magic != client_context_magic) { fault(RPC_X_SS_CONTEXT_MISMATCH); return; }
    if (uuid_zero(&uuid)) {
        if (c) free_client_context(c);
        *context = NULL;
        return;
    }
    if (!c) {
        if (!binding) { fault(RPC_S_INVALID_BINDING); return; }
        c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
        if (!c) { fault(RPC_S_OUT_OF_MEMORY); return; }
        RPC_STATUS status = rpc()->binding_copy(binding, &c->binding);
        if (status != RPC_S_OK) { HeapFree(GetProcessHeap(), 0, c); fault((DWORD)status); return; }
        c->magic = client_context_magic;
        *context = c;
    }
    c->attributes = attributes;
    c->uuid = uuid;
}

void RPC_ENTRY NdrClientContextMarshall(PMIDL_STUB_MESSAGE s, NDR_CCONTEXT context, int check)
{
    if (!s) { fault(RPC_X_BAD_STUB_DATA); return; }
    if (check && !context) { fault(RPC_X_SS_IN_NULL_CONTEXT); return; }
    BYTE *p = wire_take(s, NDR_MARSHALL, 4, context_wire_bytes);
    if (p) NDRCContextMarshall(context, p);
}

void RPC_ENTRY NdrClientContextUnmarshall(PMIDL_STUB_MESSAGE s, NDR_CCONTEXT *context, RPC_BINDING_HANDLE binding)
{
    if (!s || !s->RpcMsg) { fault(RPC_X_BAD_STUB_DATA); return; }
    BYTE *p = wire_take(s, NDR_UNMARSHALL, 4, context_wire_bytes);
    if (p) NDRCContextUnmarshall(context, binding, p, s->RpcMsg->DataRepresentation);
}

/* 伺服器端：NDR_SCONTEXT 的公開部分是 userContext，管理常式寫入後由 marshall 決定建立或關閉。
 * 已發出的內容依 UUID 存於全域表；尚未發出（全零 UUID）的新內容綁定建立它的執行緒，
 * 下次同執行緒開始伺服器呼叫時回收沒有傳回的部分。沙箱沒有用戶端連線中斷事件，rundown 只保存。 */
typedef struct ServerContext {
    struct _NDR_SCONTEXT handle;
    ULONG magic;
    BOOL issued;
    DWORD thread;
    GUID uuid;
    NDR_RUNDOWN rundown;
    void *guard;
    RPC_BINDING_HANDLE binding;
    struct ServerContext *next;
} ServerContext;

static SRWLOCK server_contexts_lock = SRWLOCK_INIT;
static ServerContext *issued_contexts, *fresh_contexts;

static void unlink_context(ServerContext **list, ServerContext *c)
{
    for (ServerContext **at = list; *at; at = &(*at)->next)
        if (*at == c) { *at = c->next; return; }
}

static void reclaim_fresh_contexts(void)
{
    DWORD thread = GetCurrentThreadId();
    ServerContext *stale = NULL;
    AcquireSRWLockExclusive(&server_contexts_lock);
    for (ServerContext **at = &fresh_contexts; *at;) {
        ServerContext *c = *at;
        if (c->thread != thread) { at = &c->next; continue; }
        *at = c->next;
        c->next = stale;
        stale = c;
    }
    ReleaseSRWLockExclusive(&server_contexts_lock);
    while (stale) {
        ServerContext *next = stale->next;
        stale->magic = 0;
        HeapFree(GetProcessHeap(), 0, stale);
        stale = next;
    }
}

static ServerContext *new_server_context(void *guard, RPC_BINDING_HANDLE binding)
{
    ServerContext *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c));
    if (!c) { fault(RPC_S_OUT_OF_MEMORY); return NULL; }
    c->magic = server_context_magic;
    c->thread = GetCurrentThreadId();
    c->guard = guard;
    c->binding = binding;
    AcquireSRWLockExclusive(&server_contexts_lock);
    c->next = fresh_contexts;
    fresh_contexts = c;
    ReleaseSRWLockExclusive(&server_contexts_lock);
    return c;
}

static BOOL guard_matches(const ServerContext *c, void *guard)
{
    return guard == RPC_CONTEXT_HANDLE_DEFAULT_GUARD || c->guard == RPC_CONTEXT_HANDLE_DEFAULT_GUARD || c->guard == guard;
}

NDR_SCONTEXT RPC_ENTRY NDRSContextUnmarshall2(RPC_BINDING_HANDLE binding, void *buffer, ULONG representation,
                                              void *guard, ULONG flags)
{
    (void)flags;
    if (!buffer) return &new_server_context(guard, binding)->handle;
    ULONG attributes;
    GUID uuid;
    read_context_wire(buffer, representation, &attributes, &uuid);
    if (uuid_zero(&uuid)) return &new_server_context(guard, binding)->handle;
    ServerContext *found = NULL;
    AcquireSRWLockShared(&server_contexts_lock);
    for (ServerContext *c = issued_contexts; c; c = c->next)
        if (__builtin_memcmp(&c->uuid, &uuid, sizeof(uuid)) == 0) { found = c; break; }
    ReleaseSRWLockShared(&server_contexts_lock);
    if (!found || !guard_matches(found, guard)) { fault(RPC_X_SS_CONTEXT_MISMATCH); return NULL; }
    return &found->handle;
}

NDR_SCONTEXT RPC_ENTRY NDRSContextUnmarshallEx(RPC_BINDING_HANDLE binding, void *buffer, ULONG representation)
{
    return NDRSContextUnmarshall2(binding, buffer, representation, RPC_CONTEXT_HANDLE_DEFAULT_GUARD,
                                  RPC_CONTEXT_HANDLE_DEFAULT_FLAGS);
}

NDR_SCONTEXT RPC_ENTRY NDRSContextUnmarshall(void *buffer, ULONG representation)
{
    return NDRSContextUnmarshall2(NULL, buffer, representation, RPC_CONTEXT_HANDLE_DEFAULT_GUARD,
                                  RPC_CONTEXT_HANDLE_DEFAULT_FLAGS);
}

static ServerContext *server_context(NDR_SCONTEXT handle)
{
    ServerContext *c = (ServerContext *)handle;
    if (!c || c->magic != server_context_magic) { fault(RPC_X_SS_CONTEXT_MISMATCH); return NULL; }
    return c;
}

void RPC_ENTRY NDRSContextMarshall2(RPC_BINDING_HANDLE binding, NDR_SCONTEXT handle, void *buffer,
                                   NDR_RUNDOWN rundown, void *guard, ULONG flags)
{
    (void)flags;
    static const GUID zero;
    ServerContext *c = server_context(handle);
    if (!buffer) { fault(RPC_X_BAD_STUB_DATA); return; }
    if (!c->handle.userContext) {
        /* 管理常式關閉內容：傳回全零並移除。 */
        write_context_wire(buffer, 0, &zero);
        AcquireSRWLockExclusive(&server_contexts_lock);
        unlink_context(c->issued ? &issued_contexts : &fresh_contexts, c);
        ReleaseSRWLockExclusive(&server_contexts_lock);
        c->magic = 0;
        HeapFree(GetProcessHeap(), 0, c);
        return;
    }
    if (!c->issued) {
        GUID uuid;
        RPC_STATUS status = rpc()->uuid_create(&uuid);
        if (status != RPC_S_OK && status != RPC_S_UUID_LOCAL_ONLY) { fault((DWORD)status); return; }
        AcquireSRWLockExclusive(&server_contexts_lock);
        unlink_context(&fresh_contexts, c);
        c->uuid = uuid;
        c->issued = TRUE;
        c->rundown = rundown;
        if (guard != RPC_CONTEXT_HANDLE_DEFAULT_GUARD) c->guard = guard;
        if (binding) c->binding = binding;
        c->next = issued_contexts;
        issued_contexts = c;
        ReleaseSRWLockExclusive(&server_contexts_lock);
    } else if (rundown) c->rundown = rundown;
    write_context_wire(buffer, 0, &c->uuid);
}

void RPC_ENTRY NDRSContextMarshallEx(RPC_BINDING_HANDLE binding, NDR_SCONTEXT handle, void *buffer, NDR_RUNDOWN rundown)
{
    NDRSContextMarshall2(binding, handle, buffer, rundown, RPC_CONTEXT_HANDLE_DEFAULT_GUARD,
                         RPC_CONTEXT_HANDLE_DEFAULT_FLAGS);
}

void RPC_ENTRY NDRSContextMarshall(NDR_SCONTEXT handle, void *buffer, NDR_RUNDOWN rundown)
{
    NDRSContextMarshall2(NULL, handle, buffer, rundown, RPC_CONTEXT_HANDLE_DEFAULT_GUARD,
                         RPC_CONTEXT_HANDLE_DEFAULT_FLAGS);
}

/* 格式：FC_BIND_CONTEXT、旗標、rundown 常式索引、參數序號。嚴格內容以介面描述為 guard。 */
static void context_options(PMIDL_STUB_MESSAGE s, PFORMAT_STRING f, void **guard, ULONG *flags)
{
    if (!f || f[0] != FC_BIND_CONTEXT) { fault(RPC_X_BAD_STUB_DATA); return; }
    *guard = (f[1] & NDR_STRICT_CONTEXT_HANDLE) && s->StubDesc ? (void *)s->StubDesc->RpcInterfaceInformation
                                                               : RPC_CONTEXT_HANDLE_DEFAULT_GUARD;
    *flags = (f[1] & NDR_CONTEXT_HANDLE_SERIALIZE) ? RPC_CONTEXT_HANDLE_SERIALIZE
           : (f[1] & NDR_CONTEXT_HANDLE_NOSERIALIZE) ? RPC_CONTEXT_HANDLE_DONT_SERIALIZE
           : RPC_CONTEXT_HANDLE_DEFAULT_FLAGS;
}

static RPC_BINDING_HANDLE server_binding(PMIDL_STUB_MESSAGE s)
{
    if (!s || !s->RpcMsg) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    return s->RpcMsg->Handle;
}

NDR_SCONTEXT RPC_ENTRY NdrServerContextUnmarshall(PMIDL_STUB_MESSAGE s)
{
    RPC_BINDING_HANDLE binding = server_binding(s);
    BYTE *p = wire_take(s, NDR_UNMARSHALL, 4, context_wire_bytes);
    return NDRSContextUnmarshall2(binding, p, s->RpcMsg->DataRepresentation, RPC_CONTEXT_HANDLE_DEFAULT_GUARD,
                                  RPC_CONTEXT_HANDLE_DEFAULT_FLAGS);
}

NDR_SCONTEXT RPC_ENTRY NdrServerContextNewUnmarshall(PMIDL_STUB_MESSAGE s, PFORMAT_STRING f)
{
    RPC_BINDING_HANDLE binding = server_binding(s);
    void *guard = NULL;
    ULONG flags = 0;
    context_options(s, f, &guard, &flags);
    BYTE *p = wire_take(s, NDR_UNMARSHALL, 4, context_wire_bytes);
    if (!p) return NULL;
    NDR_SCONTEXT handle = NDRSContextUnmarshall2(binding, p, s->RpcMsg->DataRepresentation, guard, flags);
    if ((f[1] & NDR_CONTEXT_HANDLE_CANNOT_BE_NULL) && !((ServerContext *)handle)->issued)
        fault(RPC_X_SS_IN_NULL_CONTEXT);
    return handle;
}

/* 僅 [out] 的內容控制代碼：建立尚未發出的新內容供管理常式填入。 */
NDR_SCONTEXT RPC_ENTRY NdrContextHandleInitialize(PMIDL_STUB_MESSAGE s, PFORMAT_STRING f)
{
    RPC_BINDING_HANDLE binding = server_binding(s);
    void *guard = NULL;
    ULONG flags = 0;
    context_options(s, f, &guard, &flags);
    return NDRSContextUnmarshall2(binding, NULL, NDR_LOCAL_DATA_REPRESENTATION, guard, flags);
}

void RPC_ENTRY NdrServerContextMarshall(PMIDL_STUB_MESSAGE s, NDR_SCONTEXT handle, NDR_RUNDOWN rundown)
{
    RPC_BINDING_HANDLE binding = server_binding(s);
    BYTE *p = wire_take(s, NDR_MARSHALL, 4, context_wire_bytes);
    if (p) NDRSContextMarshall2(binding, handle, p, rundown, RPC_CONTEXT_HANDLE_DEFAULT_GUARD,
                                RPC_CONTEXT_HANDLE_DEFAULT_FLAGS);
}

void RPC_ENTRY NdrServerContextNewMarshall(PMIDL_STUB_MESSAGE s, NDR_SCONTEXT handle, NDR_RUNDOWN rundown,
                                           PFORMAT_STRING f)
{
    RPC_BINDING_HANDLE binding = server_binding(s);
    void *guard = NULL;
    ULONG flags = 0;
    context_options(s, f, &guard, &flags);
    BYTE *p = wire_take(s, NDR_MARSHALL, 4, context_wire_bytes);
    if (p) NDRSContextMarshall2(binding, handle, p, rundown, guard, flags);
}

/* ---- 資料表示轉換：傳送端整數為大端時就地換位元組序，結束後回到緩衝區起點 ---- */

static BOOL needs_conversion(PMIDL_STUB_MESSAGE s)
{
    if (!s || !s->RpcMsg) { fault(RPC_X_BAD_STUB_DATA); return FALSE; }
    ULONG representation = s->RpcMsg->DataRepresentation & 0xffff;
    if (representation == NDR_LOCAL_DATA_REPRESENTATION) return FALSE;
    /* 只支援 ASCII 字元與 IEEE 浮點；EBCDIC、VAX、Cray、IBM 浮點沒有對應表。 */
    if ((representation & 0x0f) || (representation >> 8)) { fault(RPC_X_BAD_STUB_DATA); return FALSE; }
    return (representation & 0xf0) != NDR_LITTLE_ENDIAN;
}

static void convert_type(PMIDL_STUB_MESSAGE s, BYTE type, PFORMAT_STRING f)
{
    if (is_scalar(type)) scalar_walk(s, NDR_CONVERT, NULL, type, FALSE);
    else if (f) walk(s, NDR_CONVERT, NULL, f, FALSE);
    else fault(RPC_X_BAD_STUB_DATA);
}

static PFORMAT_STRING type_format(PMIDL_STUB_MESSAGE s, unsigned offset)
{
    if (!s->StubDesc || !s->StubDesc->pFormatTypes) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    return s->StubDesc->pFormatTypes + offset;
}

/* Oif 參數描述：PARAM_ATTRIBUTES<2>、堆疊位移<2>、型別位移或基本型別<2>。 */
void RPC_ENTRY NdrConvert2(PMIDL_STUB_MESSAGE s, PFORMAT_STRING f, LONG count)
{
    if (!needs_conversion(s)) return;
    if (!f || count < 0) { fault(RPC_X_BAD_STUB_DATA); return; }
    BYTE *start = s->Buffer;
    s->pPointerQueueState = NULL;
    for (LONG i = 0; i < count; ++i, f += 6) {
        PARAM_ATTRIBUTES a;
        uint16_t bits = fmt_u16(f);
        __builtin_memcpy(&a, &bits, sizeof(a));
        BOOL wanted = s->IsClient ? (a.IsOut || a.IsReturn) : a.IsIn;
        if (!wanted || a.IsPipe) continue;
        if (a.IsBasetype) convert_type(s, f[4], NULL);
        else convert_type(s, 0, type_format(s, fmt_u16(f + 4)));
    }
    s->Buffer = start;
}

/* -Os 參數清單：FC_IN_PARAM_BASETYPE 型別、FC_IN_PARAM／FC_IN_OUT_PARAM／FC_OUT_PARAM／FC_RETURN_PARAM
 * 堆疊大小<1> 型別位移<2>、FC_RETURN_PARAM_BASETYPE 型別；以 FC_END 或傳回值結束。 */
void RPC_ENTRY NdrConvert(PMIDL_STUB_MESSAGE s, PFORMAT_STRING f)
{
    if (!needs_conversion(s)) return;
    if (!f) { fault(RPC_X_BAD_STUB_DATA); return; }
    BYTE *start = s->Buffer;
    s->pPointerQueueState = NULL;
    for (;;) {
        BYTE kind = f[0];
        BOOL in, out;
        switch (kind) {
        case FC_END: s->Buffer = start; return;
        case FC_IN_PARAM_BASETYPE:
            if (!s->IsClient) convert_type(s, f[1], NULL);
            f += 2;
            continue;
        case FC_RETURN_PARAM_BASETYPE:
            if (s->IsClient) convert_type(s, f[1], NULL);
            s->Buffer = start;
            return;
        case FC_IN_PARAM: case FC_IN_PARAM_NO_FREE_INST: in = TRUE; out = FALSE; break;
        case FC_IN_OUT_PARAM: in = out = TRUE; break;
        case FC_OUT_PARAM: in = FALSE; out = TRUE; break;
        case FC_RETURN_PARAM: in = FALSE; out = TRUE; break;
        default: fault(RPC_X_BAD_STUB_DATA); return;
        }
        if (s->IsClient ? out : in) convert_type(s, 0, type_format(s, fmt_u16(f + 2)));
        f += 4;
        if (kind == FC_RETURN_PARAM) { s->Buffer = start; return; }
    }
}
