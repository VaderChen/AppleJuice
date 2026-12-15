/* MES 型別與程序序列化（pickling）。與純量序列化共用 MesStream 與共同標頭；資料以 NDR 2.0 型別引擎編解碼。
 * 型別：每筆有 8 位元組私有標頭（資料長度補齊到 8、0xcccccccc），資料補齊到 8。
 * 程序：56 位元組程序標頭（版本、資料表示、傳輸語法、介面識別、程序序號、資料表示、資料長度）後接 [in] 參數。 */

enum { mes_type_header = 8, mes_proc_header = 56, mes_pickling_new_corr = 0x2 };

typedef struct {
    MesStream *stream;
    const MIDL_STUB_DESC *desc;
    const MIDL_TYPE_PICKLING_INFO *info;
    PFORMAT_STRING format;
    BYTE *object;
    MIDL_STUB_MESSAGE s;
    RPC_MESSAGE rpc;
    BYTE *data;                       /* 解碼時的連續資料（增量模式為暫存複本） */
    BOOL owned;
    size_t result;
    BYTE corr_cache[256];
} MesTypeCall;

static MesStream *mes_stream(handle_t handle)
{
    MesStream *s = handle;
    if (!s || s->guard != mes_guard(s)) { fault(RPC_S_INVALID_ARG); return NULL; }
    return s;
}

static void mes_message(MesTypeCall *m, BOOL big_endian)
{
    MIDL_STUB_MESSAGE *s = &m->s;
    __builtin_memset(s, 0, sizeof(*s));
    __builtin_memset(&m->rpc, 0, sizeof(m->rpc));
    m->rpc.DataRepresentation = big_endian ? 0 : NDR_LOCAL_DATA_REPRESENTATION;
    s->RpcMsg = &m->rpc;
    s->StubDesc = m->desc;
    s->pfnAllocate = m->desc->pfnAllocate;
    s->pfnFree = m->desc->pfnFree;
    s->IsClient = TRUE;               /* 解碼一律配置新記憶體，不指向串流內容 */
    s->dwDestContext = MSHCTX_DIFFERENTMACHINE;
    if (m->info && (m->info->Flags & mes_pickling_new_corr)) {
        s->CorrDespIncrement = 2;
        NdrCorrelationInitialize(s, m->corr_cache, sizeof(m->corr_cache), 0);
    }
}

static void mes_release(MesTypeCall *m)
{
    if (m->s.pCorrInfo) NdrCorrelationFree(&m->s);
    if (m->owned && m->data) HeapFree(GetProcessHeap(), 0, m->data);
    m->data = NULL;
    m->owned = FALSE;
}

static ULONG mes_round8(ULONG value)
{
    return checked_sum(value, -value & 7u);
}

static void mes_require_ndr20(const MesStream *stream)
{
    /* NDR64 編碼控制代碼，或已由簡單型別以版本 2 標頭開始的串流。 */
    if (stream->mode.operation == MES_ENCODE_NDR64 || stream->version == 2) fault(RPC_S_UNSUPPORTED_TRANS_SYN);
}

/* 程序標頭第 2 位元組：0x10 為小端（與型別標頭相同）；另有實作寫 0x01，解碼時一併視為小端。 */
static BOOL mes_proc_big_endian(BYTE order, BOOL *big)
{
    if (order != 0x10 && order != 0x01 && order != 0) return FALSE;
    *big = order == 0;
    return TRUE;
}

/* 編碼大小：共同標頭（串流第一筆）＋私有標頭＋資料。 */
static void type_size_body(void *context)
{
    MesTypeCall *m = context;
    mes_require_ndr20(m->stream);
    mes_message(m, FALSE);
    m->s.BufferLength = 0;
    walk(&m->s, NDR_SIZE, m->object, m->format, FALSE);
    m->result = mes_round8(m->s.BufferLength);
}

static void write_common_header(BYTE *wire)
{
    wire[0] = 1;
    wire[1] = 0x10;
    wire[2] = mes_v1_header;
    wire[3] = 0;
    store_u32(wire + 4, 0xccccccccu);
}

static void type_encode_body(void *context)
{
    MesTypeCall *m = context;
    if (m->stream->mode.operation == MES_DECODE) { fault(RPC_X_INVALID_ES_ACTION); return; }
    type_size_body(m);
    ULONG data = (ULONG)m->result;
    ULONG common = m->stream->version ? 0 : mes_v1_header;
    ULONG total = checked_sum(checked_sum(common, mes_type_header), data);
    m->data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total ? total : 8);
    if (!m->data) { fault(RPC_S_OUT_OF_MEMORY); return; }
    m->owned = TRUE;
    if (common) write_common_header(m->data);
    store_u32(m->data + common, data);
    store_u32(m->data + common + 4, 0);   /* [MS-RPCE] 2.2.6.2：private header 的 Filler 為 0 */
    BYTE *payload = m->data + common + mes_type_header;
    if (m->s.pCorrInfo) NdrCorrelationFree(&m->s);
    mes_message(m, FALSE);
    m->s.Buffer = m->s.BufferStart = payload;
    m->s.BufferEnd = payload + data;
    m->s.BufferLength = data;
    walk(&m->s, NDR_MARSHALL, m->object, m->format, FALSE);
    RPC_STATUS status = mes_append(m->stream, m->desc, m->data, total);
    if (status) { fault(status); return; }
    m->stream->version = 1;
}

/* 讀取並驗證共同標頭（只在串流第一筆）；傳回是否為大端資料。 */
static BOOL read_common_header(MesStream *stream)
{
    if (stream->version) {
        if (stream->version != 1) fault(RPC_S_UNSUPPORTED_TRANS_SYN);
        return stream->big_endian;
    }
    const BYTE *wire;
    RPC_STATUS status = mes_peek(stream, mes_v1_header, &wire);
    if (status) { fault(status); return FALSE; }
    if (wire[0] == 2) { fault(RPC_S_UNSUPPORTED_TRANS_SYN); return FALSE; }
    if (wire[0] != 1) { fault(RPC_X_WRONG_ES_VERSION); return FALSE; }
    BOOL big = wire[1] == 0;
    if ((wire[1] != 0x10 && !big) || wire[2] != mes_v1_header || wire[3]) { fault(RPC_X_BAD_STUB_DATA); return FALSE; }
    stream->position += mes_v1_header;
    stream->buffered = 0;
    stream->version = 1;
    stream->big_endian = (BYTE)big;
    return big;
}

static ULONG load_ordered(const BYTE *p, BOOL big)
{
    ULONG value = load_u32(p);
    return big ? __builtin_bswap32(value) : value;
}

/* 取得連續的 size 位元組：固定緩衝區直接引用，增量模式經 Read 回呼複製。 */
static BYTE *mes_take(MesTypeCall *m, ULONG size)
{
    MesStream *stream = m->stream;
    if (size > UINT32_MAX - stream->position) { fault(RPC_S_INVALID_BOUND); return NULL; }
    if (stream->mode.style != MES_INCREMENTAL_HANDLE) {
        if (size > stream->mode.capacity - stream->position) { fault(RPC_X_INVALID_BUFFER); return NULL; }
        BYTE *p = stream->mode.fixed + stream->position;
        stream->position += size;
        return p;
    }
    BYTE *copy = HeapAlloc(GetProcessHeap(), 0, size ? size : 8);
    if (!copy) { fault(RPC_S_OUT_OF_MEMORY); return NULL; }
    m->data = copy;
    m->owned = TRUE;
    ULONG have = 0;
    if (stream->buffered) {
        have = stream->buffered < size ? stream->buffered : size;
        RtlMoveMemory(copy, stream->prefix, have);
        RtlMoveMemory(stream->prefix, stream->prefix + have, stream->buffered - have);
        stream->buffered -= have;
    }
    while (have < size) {
        if (!stream->available) {
            char *fragment = NULL;
            unsigned supplied = size - have;
            stream->mode.read(stream->mode.user, &fragment, &supplied);
            if (!fragment || !supplied || supplied > UINTPTR_MAX - (uintptr_t)fragment) {
                fault(RPC_X_INVALID_BUFFER);
                return NULL;
            }
            stream->fragment = (BYTE *)fragment;
            stream->available = supplied;
        }
        ULONG take = size - have < stream->available ? size - have : stream->available;
        RtlMoveMemory(copy + have, stream->fragment, take);
        have += take;
        stream->fragment += take;
        stream->available -= take;
    }
    stream->position += size;
    return copy;
}

static void type_decode_body(void *context)
{
    MesTypeCall *m = context;
    if (m->stream->mode.operation != MES_DECODE) { fault(RPC_X_INVALID_ES_ACTION); return; }
    BOOL big = read_common_header(m->stream);
    const BYTE *wire;
    RPC_STATUS status = mes_peek(m->stream, mes_type_header, &wire);
    if (status) { fault(status); return; }
    ULONG length = load_ordered(wire, big);
    if (length & 7) { fault(RPC_X_BAD_STUB_DATA); return; }
    m->stream->position += mes_type_header;
    m->stream->buffered = 0;
    BYTE *payload = mes_take(m, length);
    mes_message(m, big);
    m->s.Buffer = m->s.BufferStart = payload;
    m->s.BufferEnd = payload + length;
    m->s.BufferLength = length;
    if (big) {
        walk(&m->s, NDR_CONVERT, NULL, m->format, FALSE);
        m->s.Buffer = payload;
        m->s.pPointerQueueState = NULL;
    }
    walk(&m->s, NDR_UNMARSHALL, m->object, m->format, FALSE);
    if (m->s.fHasNewCorrDesc) NdrCorrelationPass(&m->s);
}

static void type_free_body(void *context)
{
    MesTypeCall *m = context;
    mes_message(m, FALSE);
    walk(&m->s, NDR_FREE, m->object, m->format, FALSE);
}

static size_t mes_type_call(handle_t handle, const MIDL_TYPE_PICKLING_INFO *info, const MIDL_STUB_DESC *desc,
                            PFORMAT_STRING format, const void *object, GuardedBody body, BOOL need_stream)
{
    MesTypeCall m = {0};
    m.stream = need_stream ? mes_stream(handle) : handle;
    if (!desc || !format || !object) { fault(RPC_S_INVALID_ARG); return 0; }
    m.desc = desc;
    m.info = info;
    m.format = format;
    m.object = (BYTE *)object;
    DWORD code = guarded(body, &m);
    mes_release(&m);
    if (code) fault(code);
    return m.result;
}

static void type_align_body(void *context)
{
    MesTypeCall *m = context;
    MesStream *stream = m->stream;
    if (stream->mode.operation == MES_DECODE) { fault(RPC_X_INVALID_ES_ACTION); return; }
    type_size_body(m);
    m->result += mes_type_header + (stream->version ? 0 : mes_v1_header);
}

size_t RPC_ENTRY NdrMesTypeAlignSize2(handle_t handle, const MIDL_TYPE_PICKLING_INFO *info,
                                      const MIDL_STUB_DESC *desc, PFORMAT_STRING format, const void *object)
{
    return mes_type_call(handle, info, desc, format, object, type_align_body, TRUE);
}

size_t RPC_ENTRY NdrMesTypeAlignSize(handle_t handle, const MIDL_STUB_DESC *desc, PFORMAT_STRING format,
                                     const void *object)
{
    return NdrMesTypeAlignSize2(handle, NULL, desc, format, object);
}

void RPC_ENTRY NdrMesTypeEncode2(handle_t handle, const MIDL_TYPE_PICKLING_INFO *info, const MIDL_STUB_DESC *desc,
                                 PFORMAT_STRING format, const void *object)
{
    (void)mes_type_call(handle, info, desc, format, object, type_encode_body, TRUE);
}

void RPC_ENTRY NdrMesTypeEncode(handle_t handle, const MIDL_STUB_DESC *desc, PFORMAT_STRING format,
                                const void *object)
{
    NdrMesTypeEncode2(handle, NULL, desc, format, object);
}

void RPC_ENTRY NdrMesTypeDecode2(handle_t handle, const MIDL_TYPE_PICKLING_INFO *info, const MIDL_STUB_DESC *desc,
                                 PFORMAT_STRING format, void *object)
{
    (void)mes_type_call(handle, info, desc, format, object, type_decode_body, TRUE);
}

void RPC_ENTRY NdrMesTypeDecode(handle_t handle, const MIDL_STUB_DESC *desc, PFORMAT_STRING format, void *object)
{
    NdrMesTypeDecode2(handle, NULL, desc, format, object);
}

/* 釋放解碼時配置的子物件（物件本身由呼叫端持有）。 */
void RPC_ENTRY NdrMesTypeFree2(handle_t handle, const MIDL_TYPE_PICKLING_INFO *info, const MIDL_STUB_DESC *desc,
                               PFORMAT_STRING format, void *object)
{
    (void)mes_type_call(handle, info, desc, format, object, type_free_body, FALSE);
}

/* ---- 程序序列化 ---- */

typedef struct {
    MesTypeCall mes;
    ClientCall call;
} MesProcCall;

static void write_proc_header(BYTE *wire, const RPC_CLIENT_INTERFACE *iface, ULONG proc, ULONG length)
{
    wire[0] = 1;
    wire[1] = 0x10;
    wire[2] = 0xcc;
    wire[3] = 0xcc;
    RtlMoveMemory(wire + 4, &iface->TransferSyntax, 20);
    RtlMoveMemory(wire + 24, &iface->InterfaceId, 20);
    store_u32(wire + 44, proc);
    store_u32(wire + 48, NDR_LOCAL_DATA_REPRESENTATION);
    store_u32(wire + 52, length);
}

static const RPC_CLIENT_INTERFACE *mes_interface(const MIDL_STUB_DESC *desc)
{
    const RPC_CLIENT_INTERFACE *iface = desc->RpcInterfaceInformation;
    if (!iface || iface->Length < offsetof(RPC_CLIENT_INTERFACE, Flags)) fault(RPC_S_UNKNOWN_IF);
    return iface;
}

static void proc_body(void *context)
{
    MesProcCall *p = context;
    MesTypeCall *m = &p->mes;
    ClientCall *c = &p->call;
    MesStream *stream = m->stream;
    BOOL encode = stream->mode.operation != MES_DECODE;
    mes_require_ndr20(stream);
    const RPC_CLIENT_INTERFACE *iface = mes_interface(m->desc);
    mes_message(m, FALSE);
    c->s = m->s;
    c->s.StackTop = c->stack;
    load_params(&c->s, &c->h, &c->params);
    correlation_begin(&c->s, &c->h, c->corr_cache, sizeof(c->corr_cache));
    if (encode) {
        demote_float_args(c);        /* x64 可變參數的 float 已提升為 double */
        c->s.BufferLength = 0;
        for (unsigned i = 0; i < c->params.count; ++i)
            if (c->params.items[i].attr.IsIn) client_param(c, &c->params.items[i], NDR_SIZE);
        ULONG data = mes_round8(c->s.BufferLength);
        ULONG total = checked_sum(mes_proc_header, data);
        m->data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
        if (!m->data) { fault(RPC_S_OUT_OF_MEMORY); return; }
        m->owned = TRUE;
        write_proc_header(m->data, iface, c->h.proc_num, data);
        c->rpc = m->rpc;
        c->s.RpcMsg = &c->rpc;
        c->s.Buffer = c->s.BufferStart = m->data + mes_proc_header;
        c->s.BufferEnd = c->s.Buffer + data;
        c->s.BufferLength = data;
        for (unsigned i = 0; i < c->params.count; ++i)
            if (c->params.items[i].attr.IsIn) client_param(c, &c->params.items[i], NDR_MARSHALL);
        RPC_STATUS status = mes_append(stream, m->desc, m->data, total);
        if (status) { fault(status); return; }
        stream->version = 1;
        return;
    }
    const BYTE *wire;
    RPC_STATUS status = mes_peek(stream, mes_proc_header, &wire);
    if (status) { fault(status); return; }
    if (wire[0] != 1) { fault(RPC_X_WRONG_ES_VERSION); return; }
    BOOL big;
    if (!mes_proc_big_endian(wire[1], &big)) { fault(RPC_X_BAD_STUB_DATA); return; }
    if (!mes_syntax(wire + 4, mes_ndr32)) { fault(RPC_S_UNSUPPORTED_TRANS_SYN); return; }
    if (__builtin_memcmp(wire + 24, &iface->InterfaceId, 20)) { fault(RPC_S_UNKNOWN_IF); return; }
    if (load_ordered(wire + 44, big) != c->h.proc_num) { fault(RPC_S_PROCNUM_OUT_OF_RANGE); return; }
    ULONG length = load_ordered(wire + 52, big);
    stream->position += mes_proc_header;
    stream->buffered = 0;
    stream->version = 1;
    stream->big_endian = (BYTE)big;
    BYTE *payload = mes_take(m, length);
    mes_message(m, big);
    c->s = m->s;
    c->s.StackTop = c->stack;
    c->s.Buffer = c->s.BufferStart = payload;
    c->s.BufferEnd = payload + length;
    c->s.BufferLength = length;
    c->rpc = m->rpc;
    c->s.RpcMsg = &c->rpc;
    correlation_begin(&c->s, &c->h, c->corr_cache, sizeof(c->corr_cache));
    if (big) {
        for (unsigned i = 0; i < c->params.count; ++i) {
            const Param *q = &c->params.items[i];
            if (!q->attr.IsOut || skipped_param(q)) continue;
            if (q->attr.IsBasetype) scalar_walk(&c->s, NDR_CONVERT, NULL, q->base, FALSE);
            else walk(&c->s, NDR_CONVERT, NULL, q->type, FALSE);
        }
        c->s.Buffer = payload;
        c->s.pPointerQueueState = NULL;
    }
    /* 編碼端封送 [in]、解碼端還原 [out]（含 [in, out]）到呼叫端提供的參照。 */
    for (unsigned i = 0; i < c->params.count; ++i) {
        const Param *q = &c->params.items[i];
        if (q->attr.IsOut) client_param(c, q, NDR_UNMARSHALL);
    }
    if (c->s.fHasNewCorrDesc) NdrCorrelationPass(&c->s);
}

static CLIENT_CALL_RETURN mes_proc_call(handle_t handle, const MIDL_STUB_DESC *desc, PFORMAT_STRING format,
                                        BYTE *stack, BOOL oif)
{
    CLIENT_CALL_RETURN result = {0};
    MesProcCall p = {0};
    p.mes.stream = mes_stream(handle);
    if (!desc || !format || !stack) { fault(RPC_S_INVALID_ARG); return result; }
    p.mes.desc = desc;
    p.call.desc = (PMIDL_STUB_DESC)desc;
    p.call.stack = stack;
    p.call.params.items = p.call.params.inline_items;
    parse_proc(format, oif, &p.call.h);
    DWORD code = guarded(proc_body, &p);
    if (p.call.s.pCorrInfo) NdrCorrelationFree(&p.call.s);
    p.mes.s.pCorrInfo = NULL;
    mes_release(&p.mes);
    param_release(&p.call.params);
    if (code) fault(code);
    result.Simple = p.call.ret.value;
    return result;
}

void RPC_VAR_ENTRY NdrMesProcEncodeDecode(handle_t handle, const MIDL_STUB_DESC *desc, PFORMAT_STRING format, ...)
{
    va_list args;
    va_start(args, format);
    (void)mes_proc_call(handle, desc, format, NDR_VARARG_STACK(args), FALSE);
    va_end(args);
}

CLIENT_CALL_RETURN RPC_VAR_ENTRY NdrMesProcEncodeDecode2(handle_t handle, const MIDL_STUB_DESC *desc,
                                                         PFORMAT_STRING format, ...)
{
    va_list args;
    va_start(args, format);
    CLIENT_CALL_RETURN result = mes_proc_call(handle, desc, format, NDR_VARARG_STACK(args), TRUE);
    va_end(args);
    return result;
}

/* 讀取下一筆程序的介面與程序序號，不移動串流位置。 */
RPC_STATUS RPC_ENTRY MesInqProcEncodingId(handle_t handle, PRPC_SYNTAX_IDENTIFIER iface, ULONG *proc)
{
    MesStream *stream = handle;
    if (!stream || stream->guard != mes_guard(stream) || !iface || !proc) return RPC_S_INVALID_ARG;
    if (stream->mode.operation != MES_DECODE) return RPC_X_INVALID_ES_ACTION;
    const BYTE *wire;
    RPC_STATUS status = mes_peek(stream, mes_proc_header, &wire);
    if (status) return status;
    if (wire[0] != 1) return RPC_X_WRONG_ES_VERSION;
    BOOL big;
    if (!mes_proc_big_endian(wire[1], &big)) return RPC_X_BAD_STUB_DATA;
    RtlMoveMemory(iface, wire + 24, sizeof(*iface));
    *proc = load_ordered(wire + 44, big);
    return RPC_S_OK;
}
