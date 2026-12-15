/* 非同步 RPC：RPC_ASYNC_STATE 的狀態機（RpcAsync*、I_RpcAsync*）與 NdrAsyncClientCall／NdrAsyncServerCall 共用。
 * 用戶端以同步傳輸送出並保留回覆，完成後依 NotificationType 通知；RpcAsyncCompleteCall 才還原 [out]。
 * 伺服器端管理常式取得本 DLL 配置的狀態，完成時封送回覆並以 I_RpcSend 送出。 */

enum { async_signature = 0x43595341u, async_call_magic = 0x4c4c4341u /* "ACLL" */ };

typedef struct AsyncCall {
    DWORD magic;
    BOOL is_server;
    LONG refs;                       /* 伺服器端：分派與完成各持一份，最後歸還者釋放 */
    LONG finished;                   /* 伺服器端：已由 Complete／Abort 或分派失敗取得結束權 */
    RPC_STATUS status;               /* 取消或中止的結果；0 表示依回覆內容 */
    BYTE *stack;                     /* 用戶端參數區的副本（呼叫端的堆疊在返回後失效） */
    RPC_ASYNC_STATE state;           /* 伺服器端交給管理常式的狀態 */
    ClientCall client;
    ServerCall server;
} AsyncCall;

static BOOL async_valid(const RPC_ASYNC_STATE *async)
{
    return async && async->Signature == async_signature;
}

static AsyncCall *async_of(const RPC_ASYNC_STATE *async)
{
    AsyncCall *call = async->StubInfo;
    return call && call->magic == async_call_magic ? call : NULL;
}

/* 用戶端控制代碼與呼叫的關聯以 RPC_ASYNC_STATE.Lock（保留給執行階段）保護：完成在鎖內解除關聯，
 * 取消與狀態查詢在鎖內讀寫 status，因此其他執行緒不會接觸到已釋放的呼叫。伺服器端的狀態由參照計數管理。 */
static BOOL async_lock(RPC_ASYNC_STATE *async)
{
    /* 鎖只包住幾個欄位的讀寫；長時間取不到表示控制代碼未初始化或已損毀，不無限等待。 */
    for (unsigned spins = 0; InterlockedCompareExchange(&async->Lock, 1, 0); ++spins) {
        if (spins >= 100000u) return FALSE;
        SwitchToThread();
    }
    return TRUE;
}

/* 伺服器端交給管理常式的狀態就嵌在 AsyncCall 內：只比對位址，不讀呼叫的內容，也不取鎖（生命期由參照計數管理）。 */
static AsyncCall *async_server_of(const RPC_ASYNC_STATE *async)
{
    AsyncCall *call = async->StubInfo;
    if (!call || (const BYTE *)async != (const BYTE *)call + __builtin_offsetof(AsyncCall, state)) return NULL;
    return call->magic == async_call_magic && call->is_server ? call : NULL;
}

static void async_unlock(RPC_ASYNC_STATE *async)
{
    InterlockedExchange(&async->Lock, 0);
}

RPC_STATUS RPC_ENTRY RpcAsyncInitializeHandle(PRPC_ASYNC_STATE async, unsigned int size)
{
    if (!async || size != sizeof(RPC_ASYNC_STATE)) return RPC_S_INVALID_ARG;
    async->Size = size;
    async->Signature = async_signature;
    async->Lock = 0;
    async->Flags = 0;
    async->StubInfo = NULL;
    async->RuntimeInfo = NULL;
    return RPC_S_OK;
}

static AsyncCall *async_call_new(BOOL server)
{
    AsyncCall *call = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*call));
    if (!call) return NULL;
    call->magic = async_call_magic;
    call->is_server = server;
    call->client.params.items = call->client.params.inline_items;
    call->server.params.items = call->server.params.inline_items;
    if (server) {
        call->refs = 2;
        RpcAsyncInitializeHandle(&call->state, sizeof(call->state));
        call->state.StubInfo = call;
    }
    return call;
}

static void async_call_free(AsyncCall *call)
{
    call->magic = 0;
    if (call->stack) HeapFree(GetProcessHeap(), 0, call->stack);
    HeapFree(GetProcessHeap(), 0, call);
}

RPC_STATUS RPC_ENTRY RpcAsyncRegisterInfo(PRPC_ASYNC_STATE async)
{
    return async_valid(async) ? RPC_S_OK : RPC_S_INVALID_ASYNC_HANDLE;
}

RPC_STATUS RPC_ENTRY I_RpcAsyncSetHandle(PRPC_MESSAGE message, PRPC_ASYNC_STATE async)
{
    if (!message) return RPC_S_INVALID_ARG;
    if (!async_valid(async)) return RPC_S_INVALID_ASYNC_HANDLE;
    async->RuntimeInfo = message->Handle;
    return RPC_S_OK;
}

static RPC_STATUS async_set_handle(RPC_MESSAGE *message, RPC_ASYNC_STATE *async)
{
    return I_RpcAsyncSetHandle(message, async);
}

static RPC_BINDING_HANDLE callback_binding(void)
{
    RPC_BINDING_HANDLE handle = rpc()->current_call();
    if (!handle) fault(RPC_S_NO_CALL_ACTIVE);
    return handle;
}

/* ---- 完成通知 ---- */

/* APC 執行時 async->Event 可能已被下一個事件改寫：排入時保存事件。 */
typedef struct {
    RPC_ASYNC_STATE *async;
    RPC_ASYNC_EVENT event;
    PFN_RPCNOTIFICATION_ROUTINE routine; /* 排入時取得：執行時狀態可能已完成並被改寫 */
} AsyncApc;

static void CALLBACK async_apc(ULONG_PTR parameter)
{
    AsyncApc *apc = (AsyncApc *)parameter;
    RPC_ASYNC_STATE *async = apc->async;
    RPC_ASYNC_EVENT event = apc->event;
    PFN_RPCNOTIFICATION_ROUTINE routine = apc->routine;
    HeapFree(GetProcessHeap(), 0, apc);
    routine(async, NULL, event);
}

typedef BOOL (WINAPI *PostMessageRoutine)(HWND, UINT, WPARAM, LPARAM);

static PostMessageRoutine post_message_routine(void)
{
    static PostMessageRoutine cached;
    PostMessageRoutine post = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
    if (post) return post;
    HMODULE user = GetModuleHandleW(L"user32.dll");
    if (!user) user = LoadLibraryW(L"user32.dll");   /* 只載入一次，之後沿用快取 */
    post = user ? (PostMessageRoutine)module_proc(user, "PostMessageW") : NULL;
    if (post) __atomic_store_n(&cached, post, __ATOMIC_RELEASE);
    return post;
}

/* 依 settings（呼叫者在發布前取得的設定副本）送出通知；async 只當作交給應用程式的識別值，不再讀寫。 */
static void async_dispatch(const RPC_ASYNC_STATE *settings, RPC_ASYNC_STATE *async, RPC_ASYNC_EVENT event)
{
    switch (settings->NotificationType) {
    case RpcNotificationTypeEvent:
        if (event == RpcCallComplete && settings->u.hEvent) SetEvent(settings->u.hEvent);
        break;
    case RpcNotificationTypeApc:
        if (settings->u.APC.NotificationRoutine) {
            AsyncApc *apc = HeapAlloc(GetProcessHeap(), 0, sizeof(*apc));
            if (!apc) break;
            apc->async = async;
            apc->event = event;
            apc->routine = settings->u.APC.NotificationRoutine;
            if (!QueueUserAPC(async_apc, settings->u.APC.hThread ? settings->u.APC.hThread : GetCurrentThread(),
                              (ULONG_PTR)apc))
                HeapFree(GetProcessHeap(), 0, apc);
        }
        break;
    case RpcNotificationTypeIoc:
        if (event == RpcCallComplete)
            PostQueuedCompletionStatus(settings->u.IOC.hIOPort, settings->u.IOC.dwNumberOfBytesTransferred,
                                       settings->u.IOC.dwCompletionKey, settings->u.IOC.lpOverlapped);
        break;
    case RpcNotificationTypeHwnd:
        if (event == RpcCallComplete) {
            PostMessageRoutine post = post_message_routine();
            if (post) post(settings->u.HWND.hWnd, settings->u.HWND.Msg, 0, (LPARAM)async);
        }
        break;
    case RpcNotificationTypeCallback:
        if (settings->u.NotificationRoutine) settings->u.NotificationRoutine(async, NULL, event);
        break;
    default:
        break;
    }
}

static void async_notify(RPC_ASYNC_STATE *async, RPC_ASYNC_EVENT event)
{
    async->Event = event;
    RPC_ASYNC_STATE settings = *async;
    async_dispatch(&settings, async, event);
}

/* ---- 用戶端 ---- */

typedef struct {
    PMIDL_STUB_DESC desc;
    PFORMAT_STRING format;
    AsyncCall *call;
    ClientOptions options;
    CLIENT_CALL_RETURN result;
} AsyncSend;

static void async_send_body(void *context)
{
    AsyncSend *send = context;
    send->result = client_call(send->desc, send->format, send->call->stack, TRUE, &send->options,
                               &send->call->client);
}

/* 非 RPC 例外穿過送出時：client_call 已在內層收尾，這裡只釋放呼叫狀態。 */
static void async_send_unwind(void *context)
{
    async_call_free(context);
}

/* 結束一筆已保留回覆的用戶端呼叫而不還原 [out]：釋放回覆緩衝區、繫結與參數。 */
static void async_client_discard(AsyncCall *call)
{
    client_cleanup(&call->client);
    param_release(&call->client.params);
    async_call_free(call);
}

static CLIENT_CALL_RETURN async_client_call(PMIDL_STUB_DESC desc, PFORMAT_STRING format, const BYTE *stack,
                                            BOOL promoted_floats)
{
    CLIENT_CALL_RETURN none = {0};
    if (!desc || !format || !stack) { fault(RPC_X_NULL_REF_POINTER); return none; }
    /* 非同步控制代碼一律是第一個參數。 */
    RPC_ASYNC_STATE *async = *(RPC_ASYNC_STATE *const *)stack;
    if (!async_valid(async)) { fault(RPC_S_INVALID_ASYNC_HANDLE); return none; }
    if (async->StubInfo) { fault(RPC_S_INVALID_ASYNC_CALL); return none; }
    AsyncCall *call = async_call_new(FALSE);
    unsigned bytes = proc_stack_size(format);
    if (call) call->stack = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes + 16u);
    if (!call || !call->stack) {
        if (call) async_call_free(call);
        fault(RPC_S_OUT_OF_MEMORY);
        return none;
    }
    __builtin_memcpy(call->stack, stack, bytes);
    AsyncSend send = {desc, format, call, {.promoted_floats = promoted_floats, .async = async, .keep_reply = TRUE},
                      {0}};
    DWORD code = guarded_client(async_send_body, &send, async_send_unwind, call);
    if (code || !call->client.replied) {
        async_call_free(call);
        if (code) fault(code);
        return send.result;
    }
    /* 發布前先送出「送出完成」並寫好完成事件、取得通知設定副本：發布後其他執行緒可能立即完成呼叫並釋放狀態。 */
    if (async->Flags & RPC_C_NOTIFY_ON_SEND_COMPLETE) async_notify(async, RpcSendComplete);
    async->Event = RpcCallComplete;
    RPC_ASYNC_STATE settings = *async;
    if (!async_lock(async)) { async_client_discard(call); fault(RPC_S_INVALID_ASYNC_HANDLE); return send.result; }
    if (async->StubInfo) { /* 同一個控制代碼上同時發出的另一筆呼叫已先發布 */
        async_unlock(async);
        async_client_discard(call);
        fault(RPC_S_INVALID_ASYNC_CALL);
        return send.result;
    }
    async->StubInfo = call;
    async_unlock(async);
    async_dispatch(&settings, async, RpcCallComplete);
    return send.result;
}

CLIENT_CALL_RETURN RPC_VAR_ENTRY NdrAsyncClientCall(PMIDL_STUB_DESC desc, PFORMAT_STRING format, ...)
{
    va_list args;
    va_start(args, format);
    CLIENT_CALL_RETURN result = async_client_call(desc, format, NDR_VARARG_STACK(args), sizeof(void *) == 8);
    va_end(args);
    return result;
}

static unsigned return_bytes(const Param *ret)
{
    if (!ret) return 0;
    if (ret->attr.IsBasetype) return scalar_layout(ret->base).memory;
    return sizeof(void *);
}

/* 還原時使用者回呼（user_marshal）丟出的語言例外照常傳遞：展開經過時結束這筆呼叫。 */
static void async_complete_unwind(void *context)
{
    async_client_discard(context);
}

static RPC_STATUS async_client_complete(RPC_ASYNC_STATE *async, AsyncCall *call, void *reply)
{
    ClientCall *c = &call->client;
    c->async = async;
    /* 呼叫端已在鎖內解除控制代碼與呼叫的關聯：堆疊溢位時刻意不收尾（呼叫外洩），之後的完成、取消與狀態查詢
     * 得到 RPC_S_INVALID_ASYNC_CALL，不會從讀到一半的緩衝區再還原一次。 */
    DWORD code = call->status ? (DWORD)call->status
                              : guarded_client(client_receive_body, c, async_complete_unwind, call);
    client_cleanup(c);
    if (!code && reply) {
        const Param *ret = NULL;
        for (unsigned i = 0; i < c->params.count; ++i)
            if (c->params.items[i].attr.IsReturn) ret = &c->params.items[i];
        __builtin_memcpy(reply, c->ret.bytes, return_bytes(ret));
    }
    if (code) (void)guarded(clear_outputs_body, c);
    param_release(&c->params);
    async_call_free(call);
    return code;
}

/* ---- 伺服器端 ---- */

static void async_reply_body(void *context)
{
    ServerCall *c = context;
    server_reply(c);
    c->rpc->RpcFlags |= RPC_BUFFER_COMPLETE;
    check_status(rpc()->send(c->rpc));
}

/* 歸還一份參照；分派與完成（可能在不同執行緒、順序不定）都歸還後才釋放參數與狀態。 */
static void async_server_unref(AsyncCall *call)
{
    if (InterlockedDecrement(&call->refs)) return;
    if (call->server.s.pCorrInfo) NdrCorrelationFree(&call->server.s);
    server_release(&call->server);
    async_call_free(call);
}

/* 例外穿過分派往外傳遞（rpc_server_call 不會再取回控制）：還沒有人完成就連完成端的參照一併歸還。 */
static void async_server_abandon(void *context)
{
    AsyncCall *call = context;
    if (InterlockedCompareExchange(&call->finished, 1, 0) == 0) InterlockedDecrement(&call->refs);
    async_server_unref(call);
}

/* 取得結束權：每個伺服器呼叫只能完成或中止一次。 */
static BOOL async_server_claim(AsyncCall *call)
{
    return InterlockedCompareExchange(&call->finished, 1, 0) == 0;
}

static RPC_STATUS async_server_complete(AsyncCall *call, void *reply)
{
    ServerCall *c = &call->server;
    const Param *ret = NULL;
    (void)server_return_kind(c, &ret);
    if (ret) {
        if (!ret->attr.IsBasetype && ret->type[0] == FC_BIND_CONTEXT)
            c->contexts[ret - c->params.items]->userContext = *(void **)reply;
        else __builtin_memcpy(c->args + ret->offset, reply, return_bytes(ret));
    }
    DWORD code = guarded(async_reply_body, c);
    async_server_unref(call);
    return code;
}

RPC_STATUS RPC_ENTRY RpcAsyncCompleteCall(PRPC_ASYNC_STATE async, void *reply)
{
    if (!async_valid(async)) return RPC_S_INVALID_ASYNC_HANDLE;
    AsyncCall *call = async_server_of(async);
    if (!call) {
        if (!async_lock(async)) return RPC_S_INVALID_ASYNC_HANDLE;
        call = async_of(async);
        if (call && call->is_server) call = NULL; /* 伺服器呼叫只能經自己的狀態完成 */
        if (call) async->StubInfo = NULL;
        async_unlock(async);
        return call ? async_client_complete(async, call, reply) : RPC_S_INVALID_ASYNC_CALL;
    }
    {
        /* 先做不改變狀態的檢查，失敗時呼叫仍可再完成或中止。 */
        const Param *ret = NULL;
        (void)server_return_kind(&call->server, &ret);
        if (ret && !reply) return RPC_S_INVALID_ARG;
        return async_server_claim(call) ? async_server_complete(call, reply) : RPC_S_INVALID_ASYNC_CALL;
    }
}

RPC_STATUS RPC_ENTRY RpcAsyncGetCallStatus(PRPC_ASYNC_STATE async)
{
    if (!async_valid(async)) return RPC_S_INVALID_ASYNC_HANDLE;
    /* 伺服器端的呼叫在完成前都在進行中；用戶端的回覆在送出時已收齊（中止式取消後為 RPC_S_CALL_CANCELLED）。 */
    AsyncCall *server = async_server_of(async);
    if (server) return __atomic_load_n(&server->finished, __ATOMIC_ACQUIRE) ? RPC_S_OK : RPC_S_ASYNC_CALL_PENDING;
    if (!async_lock(async)) return RPC_S_INVALID_ASYNC_HANDLE;
    AsyncCall *call = async_of(async);
    RPC_STATUS status = call && !call->is_server ? call->status : RPC_S_INVALID_ASYNC_CALL;
    async_unlock(async);
    return status;
}

RPC_STATUS RPC_ENTRY RpcAsyncCancelCall(PRPC_ASYNC_STATE async, WINBOOL abort)
{
    if (!async_valid(async)) return RPC_S_INVALID_ASYNC_HANDLE;
    if (async_server_of(async)) return RPC_S_INVALID_ASYNC_CALL;
    if (!async_lock(async)) return RPC_S_INVALID_ASYNC_HANDLE;
    AsyncCall *call = async_of(async);
    /* 回覆已完整收到：非中止式取消不改變結果；中止式取消立即結束呼叫，
     * RpcAsyncCompleteCall 傳回 RPC_S_CALL_CANCELLED 且不還原 [out]。 */
    RPC_STATUS status = !call || call->is_server ? RPC_S_INVALID_ASYNC_CALL : RPC_S_OK;
    if (!status && abort) call->status = RPC_S_CALL_CANCELLED;
    async_unlock(async);
    return status;
}

RPC_STATUS RPC_ENTRY RpcAsyncAbortCall(PRPC_ASYNC_STATE async, ULONG code)
{
    if (!async_valid(async)) return RPC_S_INVALID_ASYNC_HANDLE;
    AsyncCall *call = async_server_of(async); /* 只適用伺服器端；不接觸用戶端呼叫（可能正被其他執行緒完成） */
    if (!call || !async_server_claim(call)) return RPC_S_INVALID_ASYNC_CALL;
    ServerCall *c = &call->server;
    /* 以例外碼作為錯誤回覆：只含 4 位元組狀態。目前宿主沒有 RPC 伺服器傳輸，
     * 也沒有送出 fault PDU 的介面；接上伺服器傳輸時須改走傳輸的 fault 路徑。 */
    c->rpc->BufferLength = sizeof(ULONG);
    RPC_STATUS status = rpc()->get_buffer(c->rpc);
    if (status == RPC_S_OK) {
        store_u32(c->rpc->Buffer, code);
        c->rpc->RpcFlags |= RPC_BUFFER_COMPLETE;
        status = rpc()->send(c->rpc);
    }
    async_server_unref(call);
    return status;
}

RPC_STATUS RPC_ENTRY I_RpcAsyncAbortCall(PRPC_ASYNC_STATE async, ULONG code)
{
    return RpcAsyncAbortCall(async, code);
}

/* 舊名稱：與 RpcAsync* 同一實作。 */
RPC_STATUS RPC_ENTRY RpcInitializeAsyncHandle(PRPC_ASYNC_STATE async, unsigned int size)
{
    return RpcAsyncInitializeHandle(async, size);
}

RPC_STATUS RPC_ENTRY RpcGetAsyncCallStatus(PRPC_ASYNC_STATE async)
{
    return RpcAsyncGetCallStatus(async);
}

RPC_STATUS RPC_ENTRY RpcCompleteAsyncCall(PRPC_ASYNC_STATE async, void *reply)
{
    return RpcAsyncCompleteCall(async, reply);
}

RPC_STATUS RPC_ENTRY RpcCancelAsyncCall(PRPC_ASYNC_STATE async, WINBOOL abort)
{
    return RpcAsyncCancelCall(async, abort);
}

RPC_STATUS RPC_ENTRY RpcAbortAsyncCall(PRPC_ASYNC_STATE async, ULONG code)
{
    return RpcAsyncAbortCall(async, code);
}

RPC_STATUS RPC_ENTRY I_RpcAbortAsyncCall(PRPC_ASYNC_STATE async, ULONG code)
{
    return RpcAsyncAbortCall(async, code);
}
