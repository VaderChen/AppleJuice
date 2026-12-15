/* 呼叫端可能預置 MIDL 的暫存欄位。只初始化屬於本次呼叫的狀態。 */
#include <objidl.h>
#include <rpcproxy.h>
#include "guest_ndr_std_stub.inc"

/* 回收本執行緒前一次伺服器呼叫留下、未傳回的新內容控制代碼（guest_ndr_runtime.inc）。 */
static void reclaim_fresh_contexts(void);

static void initialize_stub(MIDL_STUB_MESSAGE *s, RPC_MESSAGE *rpc, PMIDL_STUB_DESC desc, BYTE client)
{
    s->RpcMsg = rpc;
    s->StubDesc = desc;
    s->IsClient = client;
    s->pfnAllocate = desc->pfnAllocate;
    s->pfnFree = desc->pfnFree;
    s->BufferLength = 0;
    s->ReuseBuffer = 0;
    s->StackTop = NULL;
    s->pMemoryList = NULL;
    s->pAllocAllNodesContext = NULL;
    s->pPointerQueueState = NULL;
    s->PointerBufferMark = NULL;
    s->IgnoreEmbeddedPointers = 0;
    s->FullPtrRefId = 0;
    s->PointerLength = 0;
    s->UniquePtrCount = 0;
    s->pArrayInfo = NULL;
    s->pCorrInfo = NULL;
    s->pCorrMemory = NULL;
    s->CorrDespIncrement = 0;
    s->uFlags = 0;
    s->fInDontFree = 0;
    s->fDontCallFreeInst = 0;
    s->fHasReturn = 0;
    s->fHasExtensions = 0;
    s->fHasNewCorrDesc = 0;
    s->fIsIn = 0;
    s->fIsOut = 0;
    s->fIsOicf = 0;
    s->fBufferValid = 0;
    s->fHasMemoryValidateCallback = 0;
    s->fInFree = 0;
    s->fNeedMCCP = 0;
    s->fUnused2 = 0;
    s->dwDestContext = MSHCTX_DIFFERENTMACHINE;
    s->pvDestContext = NULL;
    s->pRpcChannelBuffer = NULL;
    s->dwStubPhase = 0;
    s->pAsyncMsg = NULL;
}

void RPC_ENTRY NdrClientInitializeNew(RPC_MESSAGE *rpc, MIDL_STUB_MESSAGE *s, PMIDL_STUB_DESC desc,
                                      unsigned procedure)
{
    rpc->RpcInterfaceInformation = desc->RpcInterfaceInformation;
    rpc->ProcNum = procedure | RPC_FLAGS_VALID_BIT;
    rpc->DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    rpc->Handle = NULL;
    rpc->ReservedForRuntime = NULL;
    rpc->RpcFlags = 0;
    initialize_stub(s, rpc, desc, TRUE);
    s->BufferStart = s->BufferEnd = NULL;
}

/* RPC_MESSAGE 與 RPCOLEMESSAGE 依平台共用傳輸布局。所有位址均屬於客體。 */
_Static_assert(sizeof(RPC_MESSAGE) == sizeof(RPCOLEMESSAGE), "RPC message size");
_Static_assert(offsetof(RPC_MESSAGE, BufferLength) == offsetof(RPCOLEMESSAGE, cbBuffer), "RPC buffer length");
_Static_assert(offsetof(RPC_MESSAGE, ProcNum) == offsetof(RPCOLEMESSAGE, iMethod), "RPC method");

static void set_wire_buffer(MIDL_STUB_MESSAGE *s, ULONG length)
{
    uintptr_t base = (uintptr_t)s->RpcMsg->Buffer;
    if ((length && !base) || length > UINTPTR_MAX - base) {
        fault(RPC_X_INVALID_BUFFER);
        return;
    }
    s->Buffer = s->BufferStart = (BYTE *)base;
    s->BufferEnd = (BYTE *)(base + length);
}

BYTE *RPC_ENTRY NdrServerInitializeNew(RPC_MESSAGE *rpc, MIDL_STUB_MESSAGE *s, PMIDL_STUB_DESC desc)
{
    reclaim_fresh_contexts();
    initialize_stub(s, rpc, desc, FALSE);
    set_wire_buffer(s, rpc->BufferLength);
    s->FullPtrXlatTables = NULL;
    return NULL;
}

void RPC_ENTRY NdrStubInitialize(RPC_MESSAGE *rpc, MIDL_STUB_MESSAGE *s, PMIDL_STUB_DESC desc,
                                 IRpcChannelBuffer *channel)
{
    NdrServerInitializeNew(rpc, s, desc);
    s->pRpcChannelBuffer = channel;
    channel->lpVtbl->GetDestCtx(channel, &s->dwDestContext, &s->pvDestContext);
}

/* Flags 是 USER_MARSHAL_CB 的首欄，SDK 的四字元簽章為大端排列的 USRC。 */
enum { ndr_user_callback_signature = 0x55535243u };

RPC_STATUS RPC_ENTRY NdrGetUserMarshalInfo(ULONG *flags, ULONG level, NDR_USER_MARSHAL_INFO *out)
{
    if (level != 1 || !out) return RPC_S_INVALID_ARG;
    out->InformationLevel = level;
    out->Level1 = (NDR_USER_MARSHAL_INFO_LEVEL1){0};
    if (!flags) return RPC_S_INVALID_ARG;
    USER_MARSHAL_CB *cb = CONTAINING_RECORD(flags, USER_MARSHAL_CB, Flags);
    if (cb->Signature != ndr_user_callback_signature || !cb->pStubMsg) return RPC_S_INVALID_ARG;
    const MIDL_STUB_MESSAGE *s = cb->pStubMsg;
    out->Level1.pfnAllocate = s->pfnAllocate;
    out->Level1.pfnFree = s->pfnFree;
    out->Level1.pRpcChannelBuffer = s->pRpcChannelBuffer;
    if (cb->CBType == USER_MARSHAL_CB_MARSHALL || cb->CBType == USER_MARSHAL_CB_UNMARSHALL) {
        if (!s->RpcMsg) return RPC_X_INVALID_BUFFER;
        uintptr_t base = (uintptr_t)s->RpcMsg->Buffer, cursor = (uintptr_t)s->Buffer;
        ULONG capacity = s->RpcMsg->BufferLength;
        if ((!base && capacity) || capacity > UINTPTR_MAX - base || cursor < base || cursor - base > capacity)
            return RPC_X_INVALID_BUFFER;
        out->Level1.Buffer = s->Buffer;
        out->Level1.BufferSize = capacity - (ULONG)(cursor - base);
    }
    return RPC_S_OK;
}

RPC_STATUS RPC_ENTRY NdrMapCommAndFaultStatus(MIDL_STUB_MESSAGE *s, ULONG *comm, ULONG *exception,
                                              RPC_STATUS status)
{
    (void)s;
    if (comm) *comm = 0;
    if (exception) *exception = 0;
    ULONG *result = exception;
    switch (status) {
    case ERROR_INVALID_HANDLE:
    case RPC_S_INVALID_BINDING:
    case RPC_S_UNKNOWN_IF:
    case RPC_S_SERVER_UNAVAILABLE:
    case RPC_S_SERVER_TOO_BUSY:
    case RPC_S_CALL_FAILED_DNE:
    case RPC_S_PROTOCOL_ERROR:
    case RPC_S_UNSUPPORTED_TRANS_SYN:
    case RPC_S_UNSUPPORTED_TYPE:
    case RPC_S_PROCNUM_OUT_OF_RANGE:
    case EPT_S_NOT_REGISTERED:
    case RPC_S_COMM_FAILURE:
        result = comm;
        break;
    }
    if (!result) return status;
    *result = (ULONG)status;
    return RPC_S_OK;
}

HRESULT RPC_ENTRY NdrProxyErrorHandler(DWORD code)
{
    return HRESULT_FROM_WIN32((HRESULT)code);
}

void RPC_ENTRY NdrStubGetBuffer(IRpcStubBuffer *stub, IRpcChannelBuffer *channel, MIDL_STUB_MESSAGE *s)
{
    RPC_MESSAGE *rpc = s->RpcMsg;
    rpc->BufferLength = s->BufferLength;
    HRESULT hr = channel->lpVtbl->GetBuffer(channel, (RPCOLEMESSAGE *)rpc, stub_header(stub)->piid);
    if (FAILED(hr)) { fault((DWORD)hr); return; }
    if (rpc->BufferLength < s->BufferLength) { fault(RPC_X_INVALID_BUFFER); return; }
    set_wire_buffer(s, s->BufferLength);
}

void RPC_ENTRY NdrProxyGetBuffer(void *proxy, MIDL_STUB_MESSAGE *s)
{
    IRpcChannelBuffer *channel = s->pRpcChannelBuffer;
    if (!channel) { fault(RPC_E_DISCONNECTED); return; }
    /* MIDL 的一般與 stubless vtable 均將 piid 放在第一個方法前一槽。 */
    const CInterfaceProxyVtbl *table = CONTAINING_RECORD(((IUnknown *)proxy)->lpVtbl, CInterfaceProxyVtbl, Vtbl);
    s->dwStubPhase = PROXY_GETBUFFER;
    s->RpcMsg->BufferLength = s->BufferLength;
    HRESULT hr = channel->lpVtbl->GetBuffer(channel, (RPCOLEMESSAGE *)s->RpcMsg, table->header.piid);
    if (FAILED(hr)) { fault((DWORD)hr); return; }
    s->fBufferValid = -1;
    if (s->RpcMsg->BufferLength < s->BufferLength) { fault(RPC_X_INVALID_BUFFER); return; }
    set_wire_buffer(s, s->BufferLength);
    s->dwStubPhase = PROXY_MARSHAL;
}

void RPC_ENTRY NdrProxySendReceive(void *proxy, MIDL_STUB_MESSAGE *s)
{
    (void)proxy;
    IRpcChannelBuffer *channel = s->pRpcChannelBuffer;
    if (!channel) { fault(RPC_E_DISCONNECTED); return; }
    RPC_MESSAGE *rpc = s->RpcMsg;
    uintptr_t base = (uintptr_t)rpc->Buffer, cursor = (uintptr_t)s->Buffer;
    if (cursor < base || cursor - base > rpc->BufferLength) { fault(RPC_X_INVALID_BUFFER); return; }
    s->dwStubPhase = PROXY_SENDRECEIVE;
    rpc->BufferLength = (ULONG)(cursor - base);
    ULONG status = 0;
    HRESULT hr = channel->lpVtbl->SendReceive(channel, (RPCOLEMESSAGE *)rpc, &status);
    s->dwStubPhase = PROXY_UNMARSHAL;
    s->BufferLength = rpc->BufferLength;
    /* 通道可能在失敗時已回收輸入區。HRESULT 可直接交給呼叫端，無須讀取回覆。 */
    if (FAILED(hr)) { fault((DWORD)hr); return; }
    set_wire_buffer(s, rpc->BufferLength);
    if (hr == RPC_S_CALL_FAILED) {
        fault(rpc->BufferLength >= sizeof(DWORD) ? load_u32(s->Buffer) : RPC_X_BAD_STUB_DATA);
    }
}

void RPC_ENTRY NdrProxyFreeBuffer(void *proxy, MIDL_STUB_MESSAGE *s)
{
    (void)proxy;
    IRpcChannelBuffer *channel = s->pRpcChannelBuffer;
    if (!channel) return;
    s->pRpcChannelBuffer = NULL;
    if (s->fBufferValid) {
        s->fBufferValid = 0;
        channel->lpVtbl->FreeBuffer(channel, (RPCOLEMESSAGE *)s->RpcMsg);
    }
    channel->lpVtbl->Release(channel);
}
