/* COM 代理與存根：stubless 方法跳板、委派基底介面的轉發跳板、IPSFactoryBuffer、IRpcProxyBuffer，
 * 以及 CStdStubBuffer_Invoke、NdrStubCall2 與 RPC 伺服器入口（NdrServerCall2 等）。全部共用 Oi／Oif 直譯器。 */

/* ---- 跳板 ----
 * 每個方法一個固定長度的入口：stubless 入口載入方法序號後跳到共用常式；轉發入口把 This 換成另一個物件
 * 後跳到其 vtable 的同一槽。代理的基底介面在 This 後 6 槽，委派存根的伺服器在轉發物件後 4 槽。 */
enum { ndr_thunk_methods = 1024 };
extern const BYTE ndr_stubless_thunks[] __asm__("ndr_stubless_thunks");
extern const BYTE ndr_proxy_forward_thunks[] __asm__("ndr_proxy_forward_thunks");
extern const BYTE ndr_server_forward_thunks[] __asm__("ndr_server_forward_thunks");
LONG_PTR ndr_object_stubless(ULONG method, BYTE *args, void *extra) __asm__("ndr_object_stubless");

#define NDR_THUNK_TABLE(table, load, target)                                                                 \
    ".p2align 4\n.globl " table "\n" table ":\n.set ndr_index_" table ", 0\n.rept 1024\n" load               \
    ".byte 0xe9\n.long " target " - . - 4\n.set ndr_index_" table ", ndr_index_" table " + 1\n.endr\n"

#if defined(__i386__)
enum { ndr_thunk_bytes = 10 };
#define NDR_LOAD_INDEX(table) ".byte 0xb8\n.long ndr_index_" table "\n"
__asm__(".text\n"
        NDR_THUNK_TABLE("ndr_stubless_thunks", NDR_LOAD_INDEX("ndr_stubless_thunks"), "ndr_stubless_common")
        NDR_THUNK_TABLE("ndr_proxy_forward_thunks", NDR_LOAD_INDEX("ndr_proxy_forward_thunks"), "ndr_proxy_forward")
        NDR_THUNK_TABLE("ndr_server_forward_thunks", NDR_LOAD_INDEX("ndr_server_forward_thunks"), "ndr_server_forward")
        ".p2align 4\n"
        "ndr_stubless_common:\n"
        "    pushl %ebp\n"
        "    movl %esp, %ebp\n"
        "    subl $8, %esp\n"
        "    movl $0, -4(%ebp)\n"
        "    leal -4(%ebp), %ecx\n"
        "    pushl %ecx\n"
        "    leal 8(%ebp), %edx\n"
        "    pushl %edx\n"
        "    pushl %eax\n"
        "    call ndr_object_stubless\n"
        "    movl %edx, -8(%ebp)\n"
        "    movl -4(%ebp), %ecx\n"
        "    movl 4(%ebp), %edx\n"
        "    movl %edx, 4(%ebp,%ecx)\n"
        "    movl -8(%ebp), %edx\n"
        "    leal 4(%ebp,%ecx), %esp\n"
        "    movl (%ebp), %ebp\n"
        "    ret\n"
        "ndr_proxy_forward:\n"
        "    movl 4(%esp), %ecx\n"
        "    movl 24(%ecx), %ecx\n"
        "    movl %ecx, 4(%esp)\n"
        "    movl (%ecx), %ecx\n"
        "    jmp *(%ecx,%eax,4)\n"
        "ndr_server_forward:\n"
        "    movl 4(%esp), %ecx\n"
        "    movl 16(%ecx), %ecx\n"
        "    movl %ecx, 4(%esp)\n"
        "    movl (%ecx), %ecx\n"
        "    jmp *(%ecx,%eax,4)\n");
#else
enum { ndr_thunk_bytes = 11 };
#define NDR_LOAD_INDEX(table) ".byte 0x41, 0xba\n.long ndr_index_" table "\n"
__asm__(".text\n"
        NDR_THUNK_TABLE("ndr_stubless_thunks", NDR_LOAD_INDEX("ndr_stubless_thunks"), "ndr_stubless_common")
        NDR_THUNK_TABLE("ndr_proxy_forward_thunks", NDR_LOAD_INDEX("ndr_proxy_forward_thunks"), "ndr_proxy_forward")
        NDR_THUNK_TABLE("ndr_server_forward_thunks", NDR_LOAD_INDEX("ndr_server_forward_thunks"), "ndr_server_forward")
        ".p2align 4\n"
        ".def ndr_stubless_common; .scl 3; .type 32; .endef\n"
        ".seh_proc ndr_stubless_common\n"
        "ndr_stubless_common:\n"
        "    subq $72, %rsp\n"
        "    .seh_stackalloc 72\n"
        "    .seh_endprologue\n"
        "    movq %rcx, 80(%rsp)\n"
        "    movq %rdx, 88(%rsp)\n"
        "    movq %r8, 96(%rsp)\n"
        "    movq %r9, 104(%rsp)\n"
        "    movsd %xmm1, 32(%rsp)\n"
        "    movsd %xmm2, 40(%rsp)\n"
        "    movsd %xmm3, 48(%rsp)\n"
        "    movl %r10d, %ecx\n"
        "    leaq 80(%rsp), %rdx\n"
        "    leaq 32(%rsp), %r8\n"
        "    callq ndr_object_stubless\n"
        "    addq $72, %rsp\n"
        "    retq\n"
        "    .seh_endproc\n"
        "ndr_proxy_forward:\n"
        "    movq 48(%rcx), %rcx\n"
        "    movq (%rcx), %r11\n"
        "    jmp *(%r11,%r10,8)\n"
        "ndr_server_forward:\n"
        "    movq 32(%rcx), %rcx\n"
        "    movq (%rcx), %r11\n"
        "    jmp *(%r11,%r10,8)\n");
#endif

static void *thunk_at(const BYTE *table, unsigned method)
{
    return (void *)(table + (size_t)method * ndr_thunk_bytes);
}

/* ---- ole32 入口（rpcrt4 不靜態依賴 ole32） ---- */

typedef struct {
    HRESULT (WINAPI *ps_clsid)(REFIID, CLSID *);
    HRESULT (WINAPI *class_object)(REFCLSID, DWORD, COSERVERINFO *, REFIID, void **);
} ProxyComEntries;

static ProxyComEntries proxy_com_entries;
static INIT_ONCE proxy_com_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK load_proxy_com(PINIT_ONCE once, void *argument, void **context)
{
    (void)once; (void)argument; (void)context;
    HMODULE ole = LoadLibraryW(L"ole32.dll");
    if (!ole) return FALSE;
    proxy_com_entries.ps_clsid = module_proc(ole, "CoGetPSClsid");
    proxy_com_entries.class_object = module_proc(ole, "CoGetClassObject");
    return proxy_com_entries.ps_clsid && proxy_com_entries.class_object;
}

/* 依介面登錄的 ProxyStubClsid32 取得另一個代理／存根工廠（委派基底介面用）。 */
static HRESULT base_factory(const IID *iid, IPSFactoryBuffer **out)
{
    *out = NULL;
    if (!InitOnceExecuteOnce(&proxy_com_once, load_proxy_com, NULL, NULL)) return E_UNEXPECTED;
    CLSID clsid;
    HRESULT hr = proxy_com_entries.ps_clsid(iid, &clsid);
    if (FAILED(hr)) return hr;
    return proxy_com_entries.class_object(&clsid, CLSCTX_INPROC_SERVER, NULL, &IID_IPSFactoryBuffer, (void **)out);
}

/* ---- 介面查表 ---- */

static BOOL find_interface(const ProxyFileInfo **files, const IID *iid, const ProxyFileInfo **file, unsigned *index)
{
    if (!files || !iid) return FALSE;
    for (; *files; ++files) {
        const ProxyFileInfo *info = *files;
        for (unsigned i = 0; i < info->TableSize; ++i) {
            const CInterfaceStubVtbl *stub = info->pStubVtblList[i];
            if (stub && stub->header.piid && same_uuid(stub->header.piid, iid)) {
                *file = info;
                *index = i;
                return TRUE;
            }
        }
    }
    return FALSE;
}

static const IID *delegated_base(const ProxyFileInfo *file, unsigned index)
{
    const IID *base = file->pDelegatedIIDs ? file->pDelegatedIIDs[index] : NULL;
    return base && !same_uuid(base, &IID_IUnknown) ? base : NULL;
}

/* ---- 代理 ---- */

typedef struct {
    const IRpcProxyBufferVtbl *lpVtbl;
    const void *iface_vtbl;           /* 公開的介面指標指向此欄位 */
    LONG refs;
    IUnknown *outer;
    IRpcChannelBuffer *channel;
    IPSFactoryBuffer *factory;
    IRpcProxyBuffer *base_buffer;
    IUnknown *base_interface;         /* 委派基底介面；轉發跳板依固定位移讀取 */
    SRWLOCK lock;
} NdrProxy;

_Static_assert(offsetof(NdrProxy, base_interface) - offsetof(NdrProxy, iface_vtbl) == 6 * sizeof(void *),
               "proxy forwarding offset");
_Static_assert(sizeof(IUnknown) + sizeof(IRpcStubBuffer *) + offsetof(CStdStubBuffer, pvServerObject) ==
                   4 * sizeof(void *), "server forwarding offset");

static NdrProxy *proxy_from(void *object)
{
    return CONTAINING_RECORD(object, NdrProxy, iface_vtbl);
}

/* stubless 與委派的 vtable 由 MIDL 以 -1／0 標示，依原表快取一份填好跳板的副本（含前置的
 * pStublessProxyInfo 與 piid），程序結束前不釋放。 */
typedef struct ProxyTable {
    struct ProxyTable *next;
    const CInterfaceProxyVtbl *source;
    void **block;
} ProxyTable;

static SRWLOCK proxy_tables_lock = SRWLOCK_INIT;
static ProxyTable *proxy_tables;

/* MIDL 的代理 vtable 前置標頭在 stubless（USE_STUBLESS_PROXY）時是 {pStublessProxyInfo, piid}，否則只有 {piid}；
 * 依與存根表相同的 piid 判斷方法表從哪一槽開始。 */
static void *const *proxy_entries(const CInterfaceProxyVtbl *source, const IID *piid, BOOL *stubless_header)
{
    void *const *words = (void *const *)source;
    *stubless_header = FALSE;
    if (words[0] == piid) return words + 1;
    if (words[1] == piid) {
        *stubless_header = TRUE;
        return words + 2;
    }
    if (words[1] && same_uuid(words[1], piid)) {
        *stubless_header = TRUE;
        return words + 2;
    }
    if (words[0] && same_uuid(words[0], piid)) return words + 1;
    return NULL;
}

static const void *proxy_vtable(const CInterfaceProxyVtbl *source, const IID *piid, ULONG methods, BOOL delegated)
{
    BOOL header;
    void *const *entries = proxy_entries(source, piid, &header);
    if (!entries) return NULL;
    BOOL stubless = FALSE, patch = FALSE;
    for (ULONG i = 0; i < methods; ++i) {
        if (entries[i] == (void *)-1) stubless = patch = TRUE;
        else if (!entries[i]) patch = TRUE;
    }
    if (!patch) return entries;
    if (methods > ndr_thunk_methods) return NULL;
    AcquireSRWLockShared(&proxy_tables_lock);
    for (ProxyTable *t = proxy_tables; t; t = t->next)
        if (t->source == source) {
            ReleaseSRWLockShared(&proxy_tables_lock);
            return t->block + 2;
        }
    ReleaseSRWLockShared(&proxy_tables_lock);
    void **block = HeapAlloc(GetProcessHeap(), 0, (2 + methods) * sizeof(void *));
    ProxyTable *table = HeapAlloc(GetProcessHeap(), 0, sizeof(*table));
    if (!block || !table) {
        if (block) HeapFree(GetProcessHeap(), 0, block);
        if (table) HeapFree(GetProcessHeap(), 0, table);
        return NULL;
    }
    if (stubless && !header) {
        HeapFree(GetProcessHeap(), 0, block);
        HeapFree(GetProcessHeap(), 0, table);
        return NULL;
    }
    block[0] = header ? (void *)entries[-2] : NULL;
    block[1] = (void *)entries[-1];
    for (ULONG i = 0; i < methods; ++i) {
        void *entry = entries[i];
        if (entry == (void *)-1) entry = thunk_at(ndr_stubless_thunks, i);
        else if (!entry) {
            if (!delegated || i < 3) {
                HeapFree(GetProcessHeap(), 0, block);
                HeapFree(GetProcessHeap(), 0, table);
                return NULL;
            }
            entry = thunk_at(ndr_proxy_forward_thunks, i);
        }
        block[2 + i] = entry;
    }
    table->source = source;
    table->block = block;
    AcquireSRWLockExclusive(&proxy_tables_lock);
    for (ProxyTable *t = proxy_tables; t; t = t->next)
        if (t->source == source) {
            ReleaseSRWLockExclusive(&proxy_tables_lock);
            HeapFree(GetProcessHeap(), 0, block);
            HeapFree(GetProcessHeap(), 0, table);
            return t->block + 2;
        }
    table->next = proxy_tables;
    proxy_tables = table;
    ReleaseSRWLockExclusive(&proxy_tables_lock);
    return block + 2;
}

static HRESULT STDMETHODCALLTYPE proxy_query(IRpcProxyBuffer *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid || (!same_uuid(iid, &IID_IUnknown) && !same_uuid(iid, &IID_IRpcProxyBuffer))) return E_NOINTERFACE;
    iface->lpVtbl->AddRef(iface);
    *out = iface;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE proxy_add_ref(IRpcProxyBuffer *iface)
{
    return (ULONG)InterlockedIncrement(&((NdrProxy *)iface)->refs);
}

static void STDMETHODCALLTYPE proxy_disconnect(IRpcProxyBuffer *iface)
{
    NdrProxy *proxy = (NdrProxy *)iface;
    if (proxy->base_buffer) proxy->base_buffer->lpVtbl->Disconnect(proxy->base_buffer);
    AcquireSRWLockExclusive(&proxy->lock);
    IRpcChannelBuffer *channel = proxy->channel;
    proxy->channel = NULL;
    ReleaseSRWLockExclusive(&proxy->lock);
    if (channel) channel->lpVtbl->Release(channel);
}

static ULONG STDMETHODCALLTYPE proxy_release(IRpcProxyBuffer *iface)
{
    NdrProxy *proxy = (NdrProxy *)iface;
    LONG remaining = InterlockedDecrement(&proxy->refs);
    if (!remaining) {
        proxy_disconnect(iface);
        if (proxy->base_buffer) proxy->base_buffer->lpVtbl->Release(proxy->base_buffer);
        proxy->factory->lpVtbl->Release(proxy->factory);
        HeapFree(GetProcessHeap(), 0, proxy);
    }
    return (ULONG)remaining;
}

static HRESULT STDMETHODCALLTYPE proxy_connect(IRpcProxyBuffer *iface, IRpcChannelBuffer *channel)
{
    NdrProxy *proxy = (NdrProxy *)iface;
    if (!channel) return E_INVALIDARG;
    channel->lpVtbl->AddRef(channel);
    AcquireSRWLockExclusive(&proxy->lock);
    IRpcChannelBuffer *old = proxy->channel;
    proxy->channel = channel;
    ReleaseSRWLockExclusive(&proxy->lock);
    if (old) old->lpVtbl->Release(old);
    return proxy->base_buffer ? proxy->base_buffer->lpVtbl->Connect(proxy->base_buffer, channel) : S_OK;
}

static const IRpcProxyBufferVtbl proxy_buffer_vtbl = {
    proxy_query, proxy_add_ref, proxy_release, proxy_connect, proxy_disconnect,
};

HRESULT STDMETHODCALLTYPE IUnknown_QueryInterface_Proxy(IUnknown *self, REFIID iid, void **out)
{
    IUnknown *outer = proxy_from(self)->outer;
    return outer->lpVtbl->QueryInterface(outer, iid, out);
}

ULONG STDMETHODCALLTYPE IUnknown_AddRef_Proxy(IUnknown *self)
{
    IUnknown *outer = proxy_from(self)->outer;
    return outer->lpVtbl->AddRef(outer);
}

ULONG STDMETHODCALLTYPE IUnknown_Release_Proxy(IUnknown *self)
{
    IUnknown *outer = proxy_from(self)->outer;
    return outer->lpVtbl->Release(outer);
}

void RPC_ENTRY NdrProxyInitialize(void *self, PRPC_MESSAGE rpc, PMIDL_STUB_MESSAGE s, PMIDL_STUB_DESC desc,
                                  unsigned int proc)
{
    if (!self || !rpc || !s) { fault(RPC_X_NULL_REF_POINTER); return; }
    NdrClientInitializeNew(rpc, s, desc, proc);
    NdrProxy *proxy = proxy_from(self);
    AcquireSRWLockShared(&proxy->lock);
    IRpcChannelBuffer *channel = proxy->channel;
    if (channel) channel->lpVtbl->AddRef(channel);
    ReleaseSRWLockShared(&proxy->lock);
    if (!channel) { fault((DWORD)RPC_E_DISCONNECTED); return; }
    s->pRpcChannelBuffer = channel;
    s->dwStubPhase = PROXY_CALCSIZE;
    HRESULT hr = channel->lpVtbl->GetDestCtx(channel, &s->dwDestContext, &s->pvDestContext);
    if (FAILED(hr)) {
        /* 產生碼的 NdrProxyInitialize 在 RpcTryFinally 之外：失敗時自行歸還通道參照。 */
        s->pRpcChannelBuffer = NULL;
        channel->lpVtbl->Release(channel);
        fault((DWORD)hr);
    }
}

/* ---- DCOM 非同步呼叫（Begin_／Finish_ 成對方法） ----
 * Begin_ 送出 [in] 參數並保留回覆，Finish_ 以自己的參數描述還原 [out]。狀態依呼叫物件的介面指標保存。 */
typedef struct DcomCall {
    struct DcomCall *next;
    void *object;
    BOOL ready;                      /* Begin_ 已完成，可由 Finish_ 取走 */
    ClientCall call;
} DcomCall;

static SRWLOCK dcom_calls_lock = SRWLOCK_INIT;
static DcomCall *dcom_calls;


static DcomCall *take_dcom_call(void *object)
{
    AcquireSRWLockExclusive(&dcom_calls_lock);
    DcomCall **link = &dcom_calls;
    while (*link && ((*link)->object != object || !(*link)->ready)) link = &(*link)->next;
    DcomCall *found = *link;
    if (found) *link = found->next;
    ReleaseSRWLockExclusive(&dcom_calls_lock);
    return found;
}

/* 同一呼叫物件同時只能有一筆：檢查與登記在同一把鎖內，登記後待 Begin_ 完成才可被 Finish_ 取走。 */
static BOOL reserve_dcom_call(DcomCall *pending)
{
    AcquireSRWLockExclusive(&dcom_calls_lock);
    DcomCall *found = dcom_calls;
    while (found && found->object != pending->object) found = found->next;
    if (!found) {
        pending->next = dcom_calls;
        dcom_calls = pending;
    }
    ReleaseSRWLockExclusive(&dcom_calls_lock);
    return !found;
}

static void drop_dcom_call(DcomCall *pending)
{
    AcquireSRWLockExclusive(&dcom_calls_lock);
    for (DcomCall **link = &dcom_calls; *link; link = &(*link)->next)
        if (*link == pending) { *link = pending->next; break; }
    ReleaseSRWLockExclusive(&dcom_calls_lock);
}

typedef struct {
    PMIDL_STUB_DESC desc;
    PFORMAT_STRING format;
    BYTE *stack;
    ClientOptions options;
    DcomCall *pending;
    CLIENT_CALL_RETURN result;
} DcomBegin;

static void dcom_begin_body(void *context)
{
    DcomBegin *b = context;
    b->result = client_call(b->desc, b->format, b->stack, TRUE, &b->options, &b->pending->call);
}

/* 例外穿過 Begin_（client_call 已在內層收尾）：撤銷登記並釋放保留的呼叫。 */
static void dcom_begin_unwind(void *context)
{
    drop_dcom_call(context);
    HeapFree(GetProcessHeap(), 0, context);
}

static HRESULT dcom_begin(PMIDL_STUB_DESC desc, PFORMAT_STRING format, BYTE *stack, const ClientOptions *base)
{
    DcomCall *pending = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pending));
    if (!pending) return E_OUTOFMEMORY;
    pending->object = *(void **)stack;
    if (!reserve_dcom_call(pending)) {
        HeapFree(GetProcessHeap(), 0, pending);
        return E_UNEXPECTED;
    }
    DcomBegin b = {desc, format, stack, base ? *base : (ClientOptions){0}, pending, {0}};
    b.options.keep_reply = TRUE;
    /* client_call 在 IgnoreObjectException 時以例外回報：先撤銷登記再重拋。 */
    DWORD code = guarded_client(dcom_begin_body, &b, dcom_begin_unwind, pending);
    if (code || !pending->call.replied) {
        drop_dcom_call(pending);
        HeapFree(GetProcessHeap(), 0, pending);
        if (code) fault(code);
        return (HRESULT)b.result.Simple;
    }
    pending->call.stack = NULL;     /* Begin_ 的參數區在返回後失效 */
    AcquireSRWLockExclusive(&dcom_calls_lock);
    pending->ready = TRUE;
    ReleaseSRWLockExclusive(&dcom_calls_lock);
    return S_OK;
}

typedef struct {
    ClientCall *c;
    PFORMAT_STRING format;
} DcomFinish;

static void dcom_finish_body(void *context)
{
    DcomFinish *f = context;
    ClientCall *c = f->c;
    ProcHeader h;
    parse_proc(f->format, TRUE, &h);
    c->h = h;                        /* 解析失敗時保留 Begin_ 的標頭，收尾仍走物件程序的釋放 */
    param_release(&c->params);
    c->s.StackTop = c->stack;
    c->zeroed = FALSE;
    load_params(&c->s, &c->h, &c->params);
    client_zero_out(c);
    client_receive(c);
}

/* 還原時使用者回呼丟出的語言例外照常傳遞：展開經過時歸還緩衝區並釋放保留的呼叫。 */
static void dcom_finish_unwind(void *context)
{
    DcomCall *pending = context;
    client_cleanup(&pending->call);
    param_release(&pending->call.params);
    HeapFree(GetProcessHeap(), 0, pending);
}

static HRESULT dcom_finish(PFORMAT_STRING format, BYTE *stack)
{
    DcomCall *pending = take_dcom_call(*(void **)stack);
    if (!pending) return RPC_E_CALL_COMPLETE;
    ClientCall *c = &pending->call;
    c->stack = stack;
    c->ret.wide = 0;
    DcomFinish f = {c, format};
    DWORD code = guarded_client(dcom_finish_body, &f, dcom_finish_unwind, pending);
    client_cleanup(c);
    HRESULT hr = code ? NdrProxyErrorHandler(code) : (HRESULT)c->ret.value;
    if (code) (void)guarded(clear_outputs_body, c);
    param_release(&c->params);
    HeapFree(GetProcessHeap(), 0, pending);
    return hr;
}

static HRESULT dcom_call(PMIDL_STUB_DESC desc, PFORMAT_STRING format, BYTE *stack, const ClientOptions *options)
{
    ProcHeader h;
    parse_proc(format, TRUE, &h);
    if (h.proc_num < 3) { fault(RPC_X_BAD_STUB_DATA); return E_FAIL; }
    return ((h.proc_num - 3) & 1) ? dcom_finish(format, stack) : dcom_begin(desc, format, stack, options);
}

CLIENT_CALL_RETURN RPC_VAR_ENTRY NdrDcomAsyncClientCall(PMIDL_STUB_DESC desc, PFORMAT_STRING format, ...)
{
    va_list args;
    va_start(args, format);
    ClientOptions options = {.promoted_floats = sizeof(void *) == 8};
    CLIENT_CALL_RETURN result;
    result.Simple = dcom_call(desc, format, NDR_VARARG_STACK(args), &options);
    va_end(args);
    return result;
}

__attribute__((used)) LONG_PTR ndr_object_stubless(ULONG method, BYTE *args, void *extra)
{
    void *const *vtbl = *(void *const **)*(void **)args;
    const MIDL_STUBLESS_PROXY_INFO *info = vtbl[-2];
    PFORMAT_STRING format = info->ProcFormatString + info->FormatStringOffset[method];
    ClientOptions options = {0};
    ProcHeader h;
    parse_proc(format, FALSE, &h);   /* 舊 Oi 依 Oi_OBJ_USE_V2_INTERPRETER 判斷，與 client_call 相同 */
#if defined(__i386__)
    /* stdcall 由被呼叫端彈出 This 與參數；MIDL 的 stack size 另含傳回值欄位，傳回值的位移才是參數總寬。
     * 舊 Oi 的傳回值放在 stack size 處，不在其內。 */
    ULONG pop = h.stack_size;
    if (h.oif && (h.opt_flags & opt_has_return))
        for (unsigned i = 0; i < h.param_count; ++i) {
            PFORMAT_STRING q = h.param_format + 6 * i;
            PARAM_ATTRIBUTES attr;
            USHORT bits = fmt_u16(q);
            __builtin_memcpy(&attr, &bits, sizeof(attr));
            if (attr.IsReturn) { pop = fmt_u16(q + 2); break; }
        }
    *(ULONG *)extra = pop;
#else
    options.float_registers = extra;
#endif
    if (h.opt_flags & opt_has_async_uuid) return dcom_call(info->pStubDesc, format, args, &options);
    return client_call(info->pStubDesc, format, args, FALSE, &options, NULL).Simple;
}

/* ---- 存根 ---- */

typedef struct {
    IRpcStubBuffer *stub;
    IRpcChannelBuffer *channel;
    RPC_MESSAGE *rpc;
    DWORD phase;
} InvokeCall;

static void invoke_body(void *context)
{
    InvokeCall *c = context;
    const CInterfaceStubHeader *header = stub_header(c->stub);
    ULONG proc = c->rpc->ProcNum & ~RPC_FLAGS_VALID_BIT;
    if (header->pDispatchTable) header->pDispatchTable[proc](c->stub, c->channel, c->rpc, &c->phase);
    else NdrStubCall2(c->stub, c->channel, c->rpc, &c->phase);
}

/* 伺服器方法執行中的任何例外都回報為伺服器錯誤；其他階段只攔截 RPC 例外。 */
static BOOL invoke_filter(DWORD code, void *context)
{
    const InvokeCall *c = context;
    return c->phase == STUB_CALL_SERVER || c->phase == STUB_CALL_SERVER_NO_HRESULT || rpc_catches(code);
}

HRESULT STDMETHODCALLTYPE CStdStubBuffer_Invoke(IRpcStubBuffer *stub, RPCOLEMESSAGE *message, IRpcChannelBuffer *channel)
{
    if (!stub || !message) return E_POINTER;
    const CInterfaceStubHeader *header = stub_header(stub);
    ULONG method = message->iMethod & ~RPC_FLAGS_VALID_BIT;
    if (method < 3 || method >= header->DispatchTableCount) return RPC_E_INVALIDMETHOD;
    if (!__atomic_load_n(&((CStdStubBuffer *)stub)->pvServerObject, __ATOMIC_ACQUIRE)) return CO_E_OBJNOTCONNECTED;
    InvokeCall c = {stub, channel, (RPC_MESSAGE *)message, STUB_UNMARSHAL};
    DWORD code = guarded_filter(invoke_body, &c, invoke_filter, &c);
    if (!code) return S_OK;
    if (c.phase == STUB_CALL_SERVER || c.phase == STUB_CALL_SERVER_NO_HRESULT) return RPC_E_SERVERFAULT;
    return (code & 0x80000000u) ? (HRESULT)code : HRESULT_FROM_WIN32(code);
}

static LONG stub_call(IRpcStubBuffer *stub, IRpcChannelBuffer *channel, PRPC_MESSAGE rpc, ULONG *phase, BOOL oif)
{
    if (!stub || !rpc) { fault(RPC_X_NULL_REF_POINTER); return 0; }
    const CInterfaceStubHeader *header = stub_header(stub);
    const MIDL_SERVER_INFO *info = header->pServerInfo;
    ULONG proc = rpc->ProcNum & ~RPC_FLAGS_VALID_BIT;
    if (!info || proc < 3 || proc >= header->DispatchTableCount) { fault(RPC_S_PROCNUM_OUT_OF_RANGE); return 0; }
    void *server = __atomic_load_n(&((CStdStubBuffer *)stub)->pvServerObject, __ATOMIC_ACQUIRE);
    if (!server) { fault((DWORD)CO_E_OBJNOTCONNECTED); return 0; }
    ServerCall c = {0};
    c.desc = (PMIDL_STUB_DESC)info->pStubDesc;
    c.format = info->ProcString + info->FmtStringOffset[proc];
    c.oif = oif;
    c.rpc = rpc;
    c.stub = stub;
    c.channel = channel;
    c.phase = (DWORD *)phase;
    c.server_object = server;
    c.routine = (*(void ***)server)[proc];
    c.thunk = info->ThunkTable ? info->ThunkTable[proc] : NULL;
    DWORD code = server_call(&c);
    if (code) fault(code);
    return S_OK;
}

LONG RPC_ENTRY NdrStubCall2(struct IRpcStubBuffer *stub, struct IRpcChannelBuffer *channel, PRPC_MESSAGE rpc,
                            ULONG *phase)
{
    return stub_call(stub, channel, rpc, phase, TRUE);
}

LONG RPC_ENTRY NdrStubCall(struct IRpcStubBuffer *stub, struct IRpcChannelBuffer *channel, PRPC_MESSAGE rpc,
                           ULONG *phase)
{
    return stub_call(stub, channel, rpc, phase, FALSE);
}

/* 伺服器若提供 ICallFactory，依 Begin_／Finish_ 拆成兩次呼叫：[in] 參數給 Begin_，[out] 參數與傳回值
 * 給 Finish_；否則與同步介面相同。 */
typedef struct {
    ServerCall call;
    IUnknown *call_object;
    BYTE *begin_args;
    BYTE *finish_args;
} AsyncStub;

static void dcom_server_body(void *context)
{
    AsyncStub *a = context;
    ServerCall *c = &a->call;
    ULONG bytes = c->h.stack_size + 16u;
    /* 兩個參數區都由 async_stub_call 釋放，Begin_／Finish_ 拋出例外也不外洩。 */
    BYTE *begin = a->begin_args = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    a->finish_args = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    if (!begin || !a->finish_args) { fault(RPC_S_OUT_OF_MEMORY); return; }
    __builtin_memcpy(begin, &a->call_object, sizeof(void *));
    __builtin_memcpy(a->finish_args, &a->call_object, sizeof(void *));
    unsigned in_at = sizeof(void *), out_at = sizeof(void *);
    const Param *ret = NULL;
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *p = &c->params.items[i];
        if (p->attr.IsReturn) { ret = p; continue; }
        unsigned next = c->h.stack_size;
        for (unsigned j = 0; j < c->params.count; ++j) {
            unsigned o = c->params.items[j].offset;
            if (!c->params.items[j].attr.IsReturn && o > p->offset && o < next) next = o;
        }
        unsigned span = next - p->offset;
        if (p->attr.IsIn) {
            __builtin_memcpy(begin + in_at, c->args + p->offset, span);
            in_at += span;
        }
        if (p->attr.IsOut) {
            __builtin_memcpy(a->finish_args + out_at, c->args + p->offset, span);
            out_at += span;
        }
    }
    void *const *vtbl = *(void *const **)a->call_object;
    unsigned method = 3 + 2 * ((c->rpc->ProcNum & ~RPC_FLAGS_VALID_BIT) - 3);
    double fp = 0;
    (void)ndr_invoke(vtbl[method], begin, in_at, 0, &fp);
    ULONG64 value = ndr_invoke(vtbl[method + 1], a->finish_args, out_at, 0, &fp);
    if (ret) __builtin_memcpy(c->args + ret->offset, &value, ret->attr.IsBasetype ? scalar_layout(ret->base).memory : 4);
}

/* 例外穿過拆分呼叫往外傳遞時歸還參數區與呼叫物件。 */
static void async_stub_abandon(void *context)
{
    AsyncStub *a = context;
    if (a->begin_args) HeapFree(GetProcessHeap(), 0, a->begin_args);
    if (a->finish_args) HeapFree(GetProcessHeap(), 0, a->finish_args);
    a->begin_args = a->finish_args = NULL;
    a->call_object->lpVtbl->Release(a->call_object);
}

static LONG async_stub_call(IRpcStubBuffer *stub, IRpcChannelBuffer *channel, PRPC_MESSAGE rpc, ULONG *phase)
{
    CStdStubBuffer *standard = (CStdStubBuffer *)stub;
    IUnknown *server = standard ? __atomic_load_n((IUnknown **)&standard->pvServerObject, __ATOMIC_ACQUIRE) : NULL;
    ICallFactory *factory = NULL;
    if (!server || !standard->pAsyncIID ||
        FAILED(server->lpVtbl->QueryInterface(server, &IID_ICallFactory, (void **)&factory)))
        return stub_call(stub, channel, rpc, phase, TRUE);
    IUnknown *call_object = NULL;
    HRESULT hr = factory->lpVtbl->CreateCall(factory, standard->pAsyncIID, NULL, standard->pAsyncIID,
                                             &call_object);
    factory->lpVtbl->Release(factory);
    if (FAILED(hr) || !call_object) return stub_call(stub, channel, rpc, phase, TRUE);
    const CInterfaceStubHeader *header = stub_header(stub);
    const MIDL_SERVER_INFO *info = header->pServerInfo;
    ULONG proc = rpc->ProcNum & ~RPC_FLAGS_VALID_BIT;
    if (!info || proc < 3 || proc >= header->DispatchTableCount) {
        call_object->lpVtbl->Release(call_object);
        fault(RPC_S_PROCNUM_OUT_OF_RANGE);
        return 0;
    }
    AsyncStub a = {0};
    a.call_object = call_object;
    ServerCall *c = &a.call;
    c->desc = (PMIDL_STUB_DESC)info->pStubDesc;
    c->format = info->ProcString + info->FmtStringOffset[proc];
    c->oif = TRUE;
    c->rpc = rpc;
    c->stub = stub;
    c->channel = channel;
    c->phase = (DWORD *)phase;
    c->server_object = server;
    c->split = dcom_server_body;
    c->split_context = &a;
    c->abandon = async_stub_abandon;
    c->abandon_context = &a;
    DWORD code = server_call(c);
    if (a.begin_args) HeapFree(GetProcessHeap(), 0, a.begin_args);
    if (a.finish_args) HeapFree(GetProcessHeap(), 0, a.finish_args);
    call_object->lpVtbl->Release(call_object);
    if (code) fault(code);
    return S_OK;
}

LONG RPC_ENTRY NdrDcomAsyncStubCall(struct IRpcStubBuffer *stub, struct IRpcChannelBuffer *channel,
                                    PRPC_MESSAGE rpc, ULONG *phase)
{
    return async_stub_call(stub, channel, rpc, phase);
}

LONG RPC_ENTRY NdrAsyncStubCall(struct IRpcStubBuffer *stub, struct IRpcChannelBuffer *channel, PRPC_MESSAGE rpc,
                                ULONG *phase)
{
    return async_stub_call(stub, channel, rpc, phase);
}

/* ---- 委派存根 ---- */

static void *server_forward_vtbl[ndr_thunk_methods];
static INIT_ONCE server_forward_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK build_server_forward(PINIT_ONCE once, void *argument, void **context)
{
    (void)once; (void)argument; (void)context;
    for (unsigned i = 0; i < ndr_thunk_methods; ++i) server_forward_vtbl[i] = thunk_at(ndr_server_forward_thunks, i);
    return TRUE;
}

static DelegatedStub *delegated_from(IRpcStubBuffer *stub)
{
    return CONTAINING_RECORD((CStdStubBuffer *)stub, DelegatedStub, stub);
}

static HRESULT STDMETHODCALLTYPE delegated_connect(IRpcStubBuffer *stub, IUnknown *server)
{
    HRESULT hr = CStdStubBuffer_Connect(stub, server);
    if (FAILED(hr)) return hr;
    IRpcStubBuffer *base = delegated_from(stub)->base;
    hr = base->lpVtbl->Connect(base, &delegated_from(stub)->forwarding_server);
    if (FAILED(hr)) CStdStubBuffer_Disconnect(stub);   /* 不留下半連線的衍生存根 */
    return hr;
}

static void STDMETHODCALLTYPE delegated_disconnect(IRpcStubBuffer *stub)
{
    IRpcStubBuffer *base = delegated_from(stub)->base;
    base->lpVtbl->Disconnect(base);
    CStdStubBuffer_Disconnect(stub);
}

static ULONG STDMETHODCALLTYPE delegated_count_refs(IRpcStubBuffer *stub)
{
    IRpcStubBuffer *base = delegated_from(stub)->base;
    return CStdStubBuffer_CountRefs(stub) + base->lpVtbl->CountRefs(base);
}

static ULONG STDMETHODCALLTYPE own_release(IRpcStubBuffer *stub)
{
    return release_standard_stub(stub, ((CStdStubBuffer *)stub)->pPSFactory, FALSE);
}

static ULONG STDMETHODCALLTYPE own_delegated_release(IRpcStubBuffer *stub)
{
    return release_standard_stub(stub, ((CStdStubBuffer *)stub)->pPSFactory, TRUE);
}

/* MIDL 的委派與非同步存根 vtable 以 0 留給執行階段；第一次取得工廠時補上。 */
static void fill_stub_vtable(IRpcStubBufferVtbl *v, BOOL delegated)
{
    if (v->QueryInterface) return;
    DWORD previous = 0;
    if (!VirtualProtect(v, sizeof(*v), PAGE_READWRITE, &previous)) return;
    v->QueryInterface = CStdStubBuffer_QueryInterface;
    v->AddRef = CStdStubBuffer_AddRef;
    if (!v->Release) v->Release = delegated ? own_delegated_release : own_release;
    v->Connect = delegated ? delegated_connect : CStdStubBuffer_Connect;
    v->Disconnect = delegated ? delegated_disconnect : CStdStubBuffer_Disconnect;
    v->Invoke = CStdStubBuffer_Invoke;
    v->IsIIDSupported = CStdStubBuffer_IsIIDSupported;
    v->CountRefs = delegated ? delegated_count_refs : CStdStubBuffer_CountRefs;
    v->DebugServerQueryInterface = CStdStubBuffer_DebugServerQueryInterface;
    v->DebugServerRelease = CStdStubBuffer_DebugServerRelease;
    VirtualProtect(v, sizeof(*v), previous, &previous);
}

/* ---- PS factory ---- */

static HRESULT STDMETHODCALLTYPE factory_query(IPSFactoryBuffer *iface, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!iid || (!same_uuid(iid, &IID_IUnknown) && !same_uuid(iid, &IID_IPSFactoryBuffer))) return E_NOINTERFACE;
    iface->lpVtbl->AddRef(iface);
    *out = iface;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE factory_add_ref(IPSFactoryBuffer *iface)
{
    return (ULONG)InterlockedIncrement(&((CStdPSFactoryBuffer *)iface)->RefCount);
}

static ULONG STDMETHODCALLTYPE factory_release(IPSFactoryBuffer *iface)
{
    return (ULONG)InterlockedDecrement(&((CStdPSFactoryBuffer *)iface)->RefCount);
}

static HRESULT STDMETHODCALLTYPE factory_create_proxy(IPSFactoryBuffer *iface, IUnknown *outer, REFIID iid,
                                                      IRpcProxyBuffer **proxy_out, void **object_out)
{
    if (!proxy_out || !object_out) return E_POINTER;
    *proxy_out = NULL;
    *object_out = NULL;
    const ProxyFileInfo *file;
    unsigned index;
    if (!find_interface(((CStdPSFactoryBuffer *)iface)->pProxyFileList, iid, &file, &index)) return E_NOINTERFACE;
    const IID *base = delegated_base(file, index);
    const CInterfaceStubHeader *header = &file->pStubVtblList[index]->header;
    const void *vtbl = proxy_vtable(file->pProxyVtblList[index], header->piid, header->DispatchTableCount, base != NULL);
    if (!vtbl) return E_OUTOFMEMORY;
    NdrProxy *proxy = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*proxy));
    if (!proxy) return E_OUTOFMEMORY;
    proxy->lpVtbl = &proxy_buffer_vtbl;
    proxy->iface_vtbl = vtbl;
    proxy->refs = 1;
    proxy->outer = outer ? outer : (IUnknown *)proxy;
    proxy->factory = iface;
    InitializeSRWLock(&proxy->lock);
    if (base) {
        IPSFactoryBuffer *other = NULL;
        HRESULT hr = base_factory(base, &other);
        if (SUCCEEDED(hr)) {
            hr = other->lpVtbl->CreateProxy(other, proxy->outer, base, &proxy->base_buffer,
                                            (void **)&proxy->base_interface);
            other->lpVtbl->Release(other);
        }
        if (FAILED(hr)) {
            HeapFree(GetProcessHeap(), 0, proxy);
            return hr;
        }
        /* 基底介面借用外層的參照；代理本身不持有，避免循環。 */
        proxy->outer->lpVtbl->Release(proxy->outer);
    }
    iface->lpVtbl->AddRef(iface);
    *proxy_out = (IRpcProxyBuffer *)proxy;
    *object_out = &proxy->iface_vtbl;
    proxy->outer->lpVtbl->AddRef(proxy->outer);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_create_stub(IPSFactoryBuffer *iface, REFIID iid, IUnknown *server,
                                                     IRpcStubBuffer **stub_out)
{
    if (!stub_out) return E_POINTER;
    *stub_out = NULL;
    const ProxyFileInfo *file;
    unsigned index;
    if (!find_interface(((CStdPSFactoryBuffer *)iface)->pProxyFileList, iid, &file, &index)) return E_NOINTERFACE;
    const CInterfaceStubVtbl *table = file->pStubVtblList[index];
    /* 補洞失敗（vtable 無法改為可寫）：不能交出有空槽的存根。 */
    if (!table->Vtbl.QueryInterface || !table->Vtbl.Connect || !table->Vtbl.Release) return E_UNEXPECTED;
    const IID *base = delegated_base(file, index);
    CStdStubBuffer *stub;
    void *allocation;
    if (base) {
        InitOnceExecuteOnce(&server_forward_once, build_server_forward, NULL, NULL);
        DelegatedStub *aggregate = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*aggregate));
        if (!aggregate) return E_OUTOFMEMORY;
        aggregate->forwarding_server.lpVtbl = (IUnknownVtbl *)server_forward_vtbl;
        IPSFactoryBuffer *other = NULL;
        HRESULT hr = base_factory(base, &other);
        if (SUCCEEDED(hr)) {
            hr = other->lpVtbl->CreateStub(other, base, NULL, &aggregate->base);
            other->lpVtbl->Release(other);
        }
        if (FAILED(hr)) {
            HeapFree(GetProcessHeap(), 0, aggregate);
            return hr;
        }
        stub = &aggregate->stub;
        allocation = aggregate;
    } else {
        stub = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*stub));
        if (!stub) return E_OUTOFMEMORY;
        allocation = stub;
    }
    (void)allocation;
    stub->lpVtbl = &table->Vtbl;
    stub->RefCount = 1;
    stub->pPSFactory = iface;
    if (file->pAsyncIIDLookup) stub->pAsyncIID = file->pAsyncIIDLookup[index];
    iface->lpVtbl->AddRef(iface);
    IRpcStubBuffer *result = (IRpcStubBuffer *)stub;
    if (server) {
        HRESULT hr = result->lpVtbl->Connect(result, server);
        if (FAILED(hr)) {
            result->lpVtbl->Release(result);
            return hr;
        }
    }
    *stub_out = result;
    return S_OK;
}

static const IPSFactoryBufferVtbl factory_vtbl = {
    factory_query, factory_add_ref, factory_release, factory_create_proxy, factory_create_stub,
};

static SRWLOCK factory_lock = SRWLOCK_INIT;

HRESULT RPC_ENTRY NdrDllGetClassObject(REFCLSID clsid, REFIID iid, void **out, const ProxyFileInfo **files,
                                       const CLSID *factory_clsid, CStdPSFactoryBuffer *factory)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!clsid || !files || !factory) return E_INVALIDARG;
    AcquireSRWLockExclusive(&factory_lock);
    if (!factory->lpVtbl) {
        for (const ProxyFileInfo **file = files; *file; ++file)
            for (unsigned i = 0; i < (*file)->TableSize; ++i) {
                CInterfaceStubVtbl *table = (CInterfaceStubVtbl *)(*file)->pStubVtblList[i];
                if (table) fill_stub_vtable(&table->Vtbl, delegated_base(*file, i) != NULL);
            }
        factory->pProxyFileList = files;
        factory->lpVtbl = &factory_vtbl;
    }
    ReleaseSRWLockExclusive(&factory_lock);
    BOOL match = factory_clsid && same_uuid(factory_clsid, clsid);
    const ProxyFileInfo *file;
    unsigned index;
    if (!match) match = find_interface(files, clsid, &file, &index);
    if (!match) return CLASS_E_CLASSNOTAVAILABLE;
    return factory_query((IPSFactoryBuffer *)factory, iid, out);
}

/* ---- RPC 伺服器入口 ---- */

static BOOL ndr20_syntax(const RPC_SYNTAX_IDENTIFIER *syntax)
{
    return syntax && __builtin_memcmp(syntax, mes_ndr32, sizeof(*syntax)) == 0;
}

static const MIDL_SYNTAX_INFO *ndr20_info(const MIDL_SYNTAX_INFO *list, ULONG count)
{
    for (ULONG i = 0; list && i < count; ++i)
        if (ndr20_syntax(&list[i].TransferSyntax)) return &list[i];
    return NULL;
}

static void rpc_server_call(PRPC_MESSAGE rpc, BOOL oif, BOOL all_syntaxes, BOOL async)
{
    if (!rpc || !rpc->RpcInterfaceInformation) { fault(RPC_X_BAD_STUB_DATA); return; }
    const RPC_SERVER_INTERFACE *iface = rpc->RpcInterfaceInformation;
    const MIDL_SERVER_INFO *info = iface->InterpreterInfo;
    ULONG proc = rpc->ProcNum & ~RPC_FLAGS_VALID_BIT;
    if (!info || !iface->DispatchTable || proc >= iface->DispatchTable->DispatchTableCount) {
        fault(RPC_S_PROCNUM_OUT_OF_RANGE);
        return;
    }
    PFORMAT_STRING proc_string = info->ProcString;
    const unsigned short *offsets = info->FmtStringOffset;
    if (all_syntaxes) {
        if (rpc->TransferSyntax && !ndr20_syntax(rpc->TransferSyntax)) { fault(RPC_S_UNSUPPORTED_TRANS_SYN); return; }
        const MIDL_SYNTAX_INFO *syntax = ndr20_info(info->pSyntaxInfo, info->nCount);
        if (syntax) {
            proc_string = syntax->ProcString;
            offsets = syntax->FmtStringOffset;
        } else if (!proc_string) {
            fault(RPC_S_UNSUPPORTED_TRANS_SYN);
            return;
        }
    }
    ServerCall local = {0};
    ServerCall *c = &local;
    AsyncCall *pending = NULL;
    if (async) {
        pending = async_call_new(TRUE);
        if (!pending) { fault(RPC_S_OUT_OF_MEMORY); return; }
        c = &pending->server;
        c->async = &pending->state;
        c->abandon = async_server_abandon;
        c->abandon_context = pending;
        pending->state.RuntimeInfo = rpc->Handle;
    }
    c->desc = (PMIDL_STUB_DESC)info->pStubDesc;
    c->format = proc_string + offsets[proc];
    c->oif = oif;
    c->rpc = rpc;
    c->routine = (void *)info->DispatchTable[proc];
    c->thunk = info->ThunkTable ? info->ThunkTable[proc] : NULL;
    DWORD code = server_call(c);
    if (pending) {
        /* 分派失敗且還沒有人完成：取得結束權並代替完成端歸還；已完成（可能在別的執行緒）則回覆已送出，
         * 不再回報例外。 */
        BOOL report = code && async_server_claim(pending);
        if (report) InterlockedDecrement(&pending->refs);
        async_server_unref(pending);
        if (report) fault(code);
        return;
    }
    if (code) fault(code);
}

void RPC_ENTRY NdrServerCall2(PRPC_MESSAGE rpc)
{
    rpc_server_call(rpc, TRUE, FALSE, FALSE);
}

void RPC_ENTRY NdrServerCall(PRPC_MESSAGE rpc)
{
    rpc_server_call(rpc, FALSE, FALSE, FALSE);
}

void RPC_ENTRY NdrServerCallAll(PRPC_MESSAGE rpc)
{
    rpc_server_call(rpc, TRUE, TRUE, FALSE);
}

void RPC_ENTRY NdrAsyncServerCall(PRPC_MESSAGE rpc)
{
    rpc_server_call(rpc, TRUE, FALSE, TRUE);
}

/* 以 MIDL 產生的存根框架單獨還原／封送參數：參數區由呼叫端提供（StackTop）。 */
typedef struct {
    ServerCall call;
    void *memory;
} PartialServer;

static void partial_setup(ServerCall *c)
{
    MIDL_STUB_MESSAGE *s = &c->s;
    parse_proc(c->format, FALSE, &c->h);
    load_params(s, &c->h, &c->params);
    c->contexts = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (c->params.count + 1) * sizeof(NDR_SCONTEXT));
    if (!c->contexts) fault(RPC_S_OUT_OF_MEMORY);
}

static void partial_unmarshall_body(void *context)
{
    PartialServer *p = context;
    ServerCall *c = &p->call;
    MIDL_STUB_MESSAGE *s = &c->s;
    if (c->channel) NdrStubInitialize(c->rpc, s, c->desc, c->channel);
    else NdrServerInitializeNew(c->rpc, s, c->desc);
    partial_setup(c);
    c->args = p->memory;
    s->StackTop = c->args;
    convert_received(s, &c->h);
    for (unsigned i = 0; i < c->params.count; ++i) server_in(c, i);
    if (s->fHasNewCorrDesc) NdrCorrelationPass(s);
}

int RPC_ENTRY NdrServerUnmarshall(struct IRpcChannelBuffer *channel, PRPC_MESSAGE rpc, PMIDL_STUB_MESSAGE s,
                                  PMIDL_STUB_DESC desc, PFORMAT_STRING format, void *params)
{
    if (!rpc || !s || !desc || !format || !params) { fault(RPC_X_NULL_REF_POINTER); return 0; }
    PartialServer p = {0};
    p.call.params.items = p.call.params.inline_items;
    p.call.desc = desc;
    p.call.format = format;
    p.call.rpc = rpc;
    p.call.channel = channel;
    p.memory = params;
    DWORD code = guarded(partial_unmarshall_body, &p);
    *s = p.call.s;
    if (p.call.contexts) HeapFree(GetProcessHeap(), 0, p.call.contexts);
    param_release(&p.call.params);
    if (code) fault(code);
    return 0;
}

static void partial_marshall_body(void *context)
{
    PartialServer *p = context;
    ServerCall *c = &p->call;
    MIDL_STUB_MESSAGE *s = &c->s;
    partial_setup(c);
    c->args = s->StackTop;
    if (!c->args) { fault(RPC_X_NULL_REF_POINTER); return; }
    /* 內容控制代碼在還原時建立；這裡依參數欄位重新取得。 */
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *q = &c->params.items[i];
        if (q->attr.IsBasetype || q->type[0] != FC_BIND_CONTEXT) continue;
        void *value;
        __builtin_memcpy(&value, c->args + q->offset, sizeof(value));
        if (q->attr.IsReturn) {
            c->contexts[i] = NdrContextHandleInitialize(s, q->type);
            c->contexts[i]->userContext = value;
        } else if (q->attr.IsOut) {
            /* [out] 內容控制代碼在參數區存放 &userContext（還原時由 NdrServerUnmarshall 建立）。 */
            if (!value) { fault(RPC_X_NULL_REF_POINTER); return; }
            c->contexts[i] = CONTAINING_RECORD(value, struct _NDR_SCONTEXT, userContext);
        }
    }
    s->BufferLength = 0;
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *q = &c->params.items[i];
        if (q->attr.IsOut || q->attr.IsReturn) server_out(c, i, NDR_SIZE);
    }
    if (c->channel) NdrStubGetBuffer(c->stub, c->channel, s);
    else NdrServerInitializeMarshall(c->rpc, s);
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *q = &c->params.items[i];
        if (q->attr.IsOut || q->attr.IsReturn) server_out(c, i, NDR_MARSHALL);
    }
    c->rpc->BufferLength = (ULONG)(s->Buffer - (BYTE *)c->rpc->Buffer);
}

void RPC_ENTRY NdrServerMarshall(struct IRpcStubBuffer *stub, struct IRpcChannelBuffer *channel,
                                 PMIDL_STUB_MESSAGE s, PFORMAT_STRING format)
{
    if (!s || !s->RpcMsg || !format) { fault(RPC_X_NULL_REF_POINTER); return; }
    PartialServer p = {0};
    p.call.params.items = p.call.params.inline_items;
    p.call.s = *s;
    p.call.desc = (PMIDL_STUB_DESC)s->StubDesc;
    p.call.format = format;
    p.call.rpc = s->RpcMsg;
    p.call.stub = stub;
    p.call.channel = channel;
    DWORD code = guarded(partial_marshall_body, &p);
    *s = p.call.s;
    if (p.call.contexts) HeapFree(GetProcessHeap(), 0, p.call.contexts);
    param_release(&p.call.params);
    if (code) fault(code);
}

/* NDR64 入口：程序描述取自 pSyntaxInfo 中的 NDR 2.0 語法（本直譯器處理 NDR 2.0 格式字串）。 */
CLIENT_CALL_RETURN RPC_VAR_ENTRY Ndr64AsyncClientCall(MIDL_STUBLESS_PROXY_INFO *info, ULONG proc, void *reply, ...)
{
    (void)reply; /* 非同步程序的傳回值由 RpcAsyncCompleteCall 取得 */
    CLIENT_CALL_RETURN none = {0};
    if (!info) { fault(RPC_X_NULL_REF_POINTER); return none; }
    const MIDL_SYNTAX_INFO *syntax = ndr20_info(info->pSyntaxInfo, info->nCount);
    PFORMAT_STRING format = syntax ? syntax->ProcString + syntax->FmtStringOffset[proc]
                                   : info->ProcFormatString ? info->ProcFormatString + info->FormatStringOffset[proc]
                                                            : NULL;
    if (!format) { fault(RPC_S_UNSUPPORTED_TRANS_SYN); return none; }
    va_list args;
    va_start(args, reply);
    CLIENT_CALL_RETURN result = async_client_call(info->pStubDesc, format, NDR_VARARG_STACK(args), sizeof(void *) == 8);
    va_end(args);
    return result;
}
