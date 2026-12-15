/* NDR32 型別引擎（Oi／Oicf 格式字串）。所有 Ndr<型別>{BufferSize,Marshall,Unmarshall,MemorySize,Free}
 * 共用同一組依格式字元分派的走訪 walk()：計算長度、序列化、還原、記憶體大小、釋放與位元組序轉換只差在
 * 動作碼，型別配置只解析一次。
 *
 * 記憶體參數一律是「物件位址」：指標型別（FC_RP..FC_FP、FC_IP）傳入存放指標值的位置，因此
 * FC_POINTER_DEREF 不需另外解參考。公開入口依 MIDL 慣例把指標值包成本地存放位置後進入。
 *
 * 建構型別內嵌指標的 referent 依 NDR（C706 14.3.12.3）延後：最外層建構型別本體之後依指標出現順序表示，
 * referent 自己的內嵌指標再延後到該 referent 之後。佇列放在 pPointerQueueState；公開入口一律是頂層
 * 呼叫（MIDL 只對參數呼叫），先清掉這個欄位：前一次呼叫中途故障留下的位址屬於已展開的堆疊。
 * 故障時溢出到 heap 的佇列不回收（量受線上資料限制，與 Windows 相同以例外結束整次呼叫）。 */
#include <objbase.h>

enum { NDR_SIZE, NDR_MARSHALL, NDR_UNMARSHALL, NDR_MEMSIZE, NDR_FREE, NDR_CONVERT };
/* 完整指標各階段的走訪旗標；釋放旗標 0x20 由 NdrFullPointerFree 使用。 */
enum { PTR_MARSHALLED = 0x01, PTR_BUF_SIZED = 0x02, PTR_UNMARSHALLED = 0x04, PTR_MEM_SIZED = 0x08,
       PTR_CONVERTED = 0x10 };
enum { user_marshal_pointer = 0xc0, user_pointer_prefix = 0x72657355u /* "User" */ };

static uint16_t fmt_u16(PFORMAT_STRING p) { return (uint16_t)(p[0] | (unsigned)p[1] << 8); }
static int16_t fmt_s16(PFORMAT_STRING p) { return (int16_t)fmt_u16(p); }
/* 格式字串內的位移以位移欄本身為基準。 */
static PFORMAT_STRING fmt_follow(PFORMAT_STRING p) { return p + fmt_s16(p); }
static unsigned corr_bytes(const MIDL_STUB_MESSAGE *msg) { return 4u + msg->CorrDespIncrement; }
static BOOL corr_present(PFORMAT_STRING corr) { return load_u32(corr) != UINT32_MAX; }

static BOOL is_scalar(BYTE c)
{
    return (c >= FC_BYTE && c <= FC_ERROR_STATUS_T) || c == FC_INT3264 || c == FC_UINT3264;
}

static BOOL pointer_type(BYTE c) { return (c >= FC_RP && c <= FC_FP) || c == FC_IP; }

static void byte_swap(BYTE *p, unsigned n)
{
    for (unsigned i = 0; i < n / 2; ++i) {
        BYTE t = p[i];
        p[i] = p[n - 1 - i];
        p[n - 1 - i] = t;
    }
}

static ULONG checked_sum(ULONG a, ULONG b)
{
    ULONG r;
    if (__builtin_add_overflow(a, b, &r)) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    return r;
}

static ULONG checked_product(ULONG a, ULONG b)
{
    ULONG r;
    if (__builtin_mul_overflow(a, b, &r)) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    return r;
}

/* 長度計算只累加 BufferLength；其餘動作取得已驗證邊界的線上位置並前進。序列化時清除對齊填充。 */
static BYTE *wire_take(MIDL_STUB_MESSAGE *msg, int op, unsigned align, ULONG bytes)
{
    if (op == NDR_FREE) return NULL;
    if (op == NDR_SIZE) {
        ULONG pad = -msg->BufferLength & (align - 1u);
        msg->BufferLength = checked_sum(checked_sum(msg->BufferLength, pad), bytes);
        return NULL;
    }
    BYTE *p = wire_span(msg, (BYTE)align, bytes);
    if (!p) return NULL;
    if (op == NDR_MARSHALL) clear_padding(msg->Buffer, p);
    msg->Buffer = p + bytes;
    return p;
}

/* 轉換只在傳送端整數格式不是小端時進行，因此 CONVERT 讀取一律先換位元組序。 */
static ULONG wire_get_ulong(MIDL_STUB_MESSAGE *msg, int op)
{
    BYTE *p = wire_take(msg, op, 4, 4);
    if (!p) return 0;
    if (op == NDR_CONVERT) byte_swap(p, 4);
    return load_u32(p);
}

static void wire_put_ulong(MIDL_STUB_MESSAGE *msg, int op, ULONG value)
{
    BYTE *p = wire_take(msg, op, 4, 4);
    if (p) store_u32(p, value);
}

static ULONG peek_count(MIDL_STUB_MESSAGE *msg)
{
    BYTE *p = wire_span(msg, 4, 4);
    return p ? load_u32(p) : 0;
}

static void memory_add(MIDL_STUB_MESSAGE *msg, unsigned align, ULONG bytes)
{
    ULONG pad = -msg->MemorySize & (align - 1u);
    msg->MemorySize = checked_sum(checked_sum(msg->MemorySize, pad), bytes);
}

static BYTE *allocate_zeroed(MIDL_STUB_MESSAGE *msg, ULONG bytes)
{
    BYTE *p = NdrAllocate(msg, bytes ? bytes : 1);
    if (p) __builtin_memset(p, 0, bytes ? bytes : 1);
    return p;
}

/* 指向 RPC 緩衝區內的資料不屬於配置器。 */
static BOOL in_wire(const MIDL_STUB_MESSAGE *msg, const void *p)
{
    uintptr_t v = (uintptr_t)p;
    if (msg->BufferStart && v >= (uintptr_t)msg->BufferStart && v < (uintptr_t)msg->BufferEnd) return TRUE;
    if (msg->RpcMsg && msg->RpcMsg->Buffer) {
        uintptr_t base = (uintptr_t)msg->RpcMsg->Buffer;
        return v >= base && v - base < msg->RpcMsg->BufferLength;
    }
    return FALSE;
}

/* ---- 相關描述元 ---- */

/* 一致性與變動計數與字串共用檢查（範圍擴充、分割與 IID 旗標）。 */
static ULONG corr_count(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING corr, BYTE *memory)
{
    ConformantString spec = sized_string(msg, 1, corr);
    ULONG value = string_capacity(msg, corr, memory);
    check_string_range(spec.range, value);
    return value;
}

/* 還原時比對線上計數與已還原（或稍後還原）的欄位；強健模式的延後比對由 NdrCorrelationPass 完成。 */
static void corr_validate(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING corr, BYTE *memory, ULONG value)
{
    ConformantString spec = sized_string(msg, 1, corr);
    check_string_range(spec.range, value);
    CorrelationEntry *pending = NULL;
    if (validate_string_capacity(msg, corr, memory, value, &pending) && pending)
        commit_string_correlation(pending, memory);
}

/* union 的 switch_is 可為負值或列舉；iid_is 取指標值。基底規則與一致性相同。 */
static int64_t corr_value(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING corr, BYTE *memory, BOOL pointer)
{
    unsigned kind = corr[0] & 0xf0, type = corr[0] & 15, op = corr[1];
    unsigned index = fmt_u16(corr + 2);
    if (kind == FC_CONSTANT_CONFORMANCE) return (int64_t)(index | (op << 16));
    BYTE *base = NULL;
    switch (kind) {
    case FC_NORMAL_CONFORMANCE: base = memory; break;
    case FC_POINTER_CONFORMANCE: base = msg->Memory; break;
    case FC_TOP_LEVEL_CONFORMANCE: case FC_TOP_LEVEL_MULTID_CONFORMANCE: base = msg->StackTop; break;
    }
    if (!base) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    if (op == FC_CALLBACK) {
        if (!msg->StubDesc || !msg->StubDesc->apfnExprEval || !msg->StubDesc->apfnExprEval[index]) {
            fault(RPC_X_BAD_STUB_DATA); return 0;
        }
        BYTE *old_stack = msg->StackTop;
        ULONG_PTR old_count = msg->MaxCount;
        msg->StackTop = base;
        msg->StubDesc->apfnExprEval[index](msg);
        ULONG_PTR value = msg->MaxCount;
        msg->StackTop = old_stack;
        msg->MaxCount = old_count;
        return pointer ? (int64_t)value : (int64_t)(LONG_PTR)value;
    }
    const BYTE *field = base + (int16_t)index;
    if (op == FC_DEREFERENCE) {
        __builtin_memcpy(&field, field, sizeof(field));
        if (!field) { fault(RPC_X_NULL_REF_POINTER); return 0; }
    }
    if (pointer) {
        ULONG_PTR value;
        __builtin_memcpy(&value, field, sizeof(value));
        return (int64_t)value;
    }
    int64_t value;
    switch (type) {
    case FC_CHAR: case FC_BYTE: case FC_USMALL: value = *field; break;
    case FC_SMALL: value = (int8_t)*field; break;
    case FC_WCHAR: case FC_USHORT: { uint16_t v; __builtin_memcpy(&v, field, 2); value = v; break; }
    case FC_SHORT: { int16_t v; __builtin_memcpy(&v, field, 2); value = v; break; }
    case FC_LONG: case FC_ENUM16: case FC_ENUM32: { int32_t v; __builtin_memcpy(&v, field, 4); value = v; break; }
    case FC_ULONG: { uint32_t v; __builtin_memcpy(&v, field, 4); value = v; break; }
    default: fault(RPC_X_BAD_STUB_DATA); return 0;
    }
    switch (op) {
    case 0: case FC_DEREFERENCE: break;
    case FC_DIV_2: value /= 2; break;
    case FC_MULT_2: value *= 2; break;
    case FC_ADD_1: ++value; break;
    case FC_SUB_1: --value; break;
    default: fault(RPC_X_BAD_STUB_DATA); return 0;
    }
    return value;
}

/* ---- 延後的 referent ---- */

typedef struct {
    PFORMAT_STRING format;   /* 指標、介面指標或 user marshal 描述 */
    BYTE *base;              /* 所屬結構起點（FC_POINTER_CONFORMANCE） */
    BYTE *target;            /* 長度／序列化：指標值（介面指標與 user marshal 為物件位址）；還原：存放位置 */
    BYTE *old;               /* 還原前存放位置原有的指標（用戶端 [in,out] 沿用既有記憶體） */
    ULONG ref_id;
} Deferred;

/* rpcndr.h 只前置宣告 NDR_POINTER_QUEUE_STATE；本實作的佇列即此型別。 */
typedef struct NDR_POINTER_QUEUE_STATE {
    Deferred *entries;
    ULONG count, capacity;
    ULONG hoisted;           /* 外層結構前置的一致性計數（巢狀一致性結構沿用） */
    Deferred inline_entries[8];
} PointerQueue;

typedef struct {
    PointerQueue queue;
    BOOL owner;
} QueueScope;

static void queue_push(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING format, BYTE *target, ULONG id, BYTE *old)
{
    PointerQueue *q = msg->pPointerQueueState;
    if (!q) { fault(RPC_S_INTERNAL_ERROR); return; }
    if (q->count == q->capacity) {
        ULONG grown;
        SIZE_T bytes;
        if (__builtin_mul_overflow(q->capacity, 2u, &grown) ||
            __builtin_mul_overflow((SIZE_T)grown, sizeof(Deferred), &bytes)) { fault(RPC_X_BAD_STUB_DATA); return; }
        Deferred *entries = HeapAlloc(GetProcessHeap(), 0, bytes);
        if (!entries) { fault(RPC_S_OUT_OF_MEMORY); return; }
        __builtin_memcpy(entries, q->entries, q->count * sizeof(Deferred));
        if (q->entries != q->inline_entries) HeapFree(GetProcessHeap(), 0, q->entries);
        q->entries = entries;
        q->capacity = grown;
    }
    q->entries[q->count++] = (Deferred){format, msg->Memory, target, old, id};
}

static void scope_open(MIDL_STUB_MESSAGE *msg, QueueScope *s)
{
    s->owner = msg->pPointerQueueState == NULL;
    if (!s->owner) return;
    s->queue.entries = s->queue.inline_entries;
    s->queue.count = 0;
    s->queue.capacity = sizeof(s->queue.inline_entries) / sizeof(s->queue.inline_entries[0]);
    s->queue.hoisted = 0;
    msg->pPointerQueueState = &s->queue;
}

static void referent(MIDL_STUB_MESSAGE *msg, int op, const Deferred *d);

/* 依序表示本體內嵌指標的 referent；處理期間清除佇列欄位，referent 的建構型別開自己的範圍。 */
static void scope_close(MIDL_STUB_MESSAGE *msg, int op, QueueScope *s)
{
    if (!s->owner) return;
    PointerQueue *q = &s->queue;
    for (ULONG i = 0; i < q->count; ++i) {
        Deferred d = q->entries[i];
        BYTE *memory = msg->Memory;
        msg->pPointerQueueState = NULL;
        msg->Memory = d.base;
        referent(msg, op, &d);
        msg->Memory = memory;
        msg->pPointerQueueState = q;
    }
    msg->pPointerQueueState = NULL;
    if (q->entries != q->inline_entries) HeapFree(GetProcessHeap(), 0, q->entries);
}

/* ---- 型別大小 ---- */

static void walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded);

static PFORMAT_STRING pointee_format(PFORMAT_STRING p)
{
    return (p[1] & FC_SIMPLE_POINTER) ? p + 2 : fmt_follow(p + 2);
}

static PFORMAT_STRING skip_layout(PFORMAT_STRING p)
{
    if (*p != FC_PP) return p;
    p += 2;
    while (*p != FC_END) {
        ULONG count;
        switch (*p) {
        case FC_NO_REPEAT: count = 1; p += 2; break;
        case FC_FIXED_REPEAT: count = fmt_u16(p + 8); p += 10; break;
        case FC_VARIABLE_REPEAT: count = fmt_u16(p + 6); p += 8; break;
        default: fault(RPC_X_BAD_STUB_DATA); return p;
        }
        p += count * 8;
    }
    return p + 1;
}

typedef struct {
    BYTE kind;                       /* 0 逐位元組複製、1 逐元素（bogus）、2 一致性字串 */
    unsigned align;
    ULONG element;                   /* 每個元素的記憶體大小 */
    ULONG fixed;                     /* 非一致性陣列的元素數 */
    PFORMAT_STRING conformance, variance, layout, element_format;
    ConformantString string;
} ArrayInfo;

static ULONG fixed_size(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING f);

static ULONG element_size(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING e)
{
    if (e[0] == FC_EMBEDDED_COMPLEX) return checked_sum(e[1], fixed_size(msg, fmt_follow(e + 2)));
    if (pointer_type(e[0])) return sizeof(void *);
    if (is_scalar(e[0])) return scalar_layout(e[0]).memory;
    fault(RPC_X_BAD_STUB_DATA);
    return 0;
}

static ArrayInfo array_info(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING f)
{
    ArrayInfo a = {0};
    unsigned cs = corr_bytes(msg);
    a.align = f[1] + 1u;
    switch (f[0]) {
    case FC_SMFARRAY: a.fixed = fmt_u16(f + 2); a.element = 1; a.layout = f + 4; break;
    case FC_LGFARRAY: a.fixed = load_u32(f + 2); a.element = 1; a.layout = f + 6; break;
    case FC_CARRAY: a.element = fmt_u16(f + 2); a.conformance = f + 4; a.layout = f + 4 + cs; break;
    case FC_CVARRAY:
        a.element = fmt_u16(f + 2); a.conformance = f + 4; a.variance = f + 4 + cs; a.layout = f + 4 + 2 * cs;
        break;
    case FC_SMVARRAY:
        a.fixed = fmt_u16(f + 4); a.element = fmt_u16(f + 6); a.variance = f + 8; a.layout = f + 8 + cs;
        break;
    case FC_LGVARRAY:
        a.fixed = load_u32(f + 6); a.element = fmt_u16(f + 10); a.variance = f + 12; a.layout = f + 12 + cs;
        break;
    case FC_BOGUS_ARRAY:
        a.kind = 1;
        a.fixed = fmt_u16(f + 2);
        if (corr_present(f + 4)) a.conformance = f + 4;
        if (corr_present(f + 4 + cs)) a.variance = f + 4 + cs;
        a.element_format = f + 4 + 2 * cs;
        a.element = element_size(msg, a.element_format);
        return a;
    case FC_C_CSTRING: case FC_C_WSTRING: case FC_C_SSTRING:
        a.kind = 2;
        a.align = 1;
        a.string = conformant_string(msg, f);
        a.element = a.string.width;
        return a;
    default:
        fault(RPC_X_BAD_STUB_DATA);
        return a;
    }
    a.element_format = skip_layout(a.layout);
    if (*a.layout != FC_PP) a.layout = NULL;
    return a;
}

static PFORMAT_STRING union_arms(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING f, ULONG *size)
{
    if (f[0] == FC_ENCAPSULATED_UNION) {
        *size = (f[1] >> 4) + (ULONG)fmt_u16(f + 2);
        return f + 4;
    }
    PFORMAT_STRING desc = fmt_follow(f + 2 + corr_bytes(msg));
    *size = fmt_u16(desc);
    return desc + 2;
}

/* 不含一致性尾端的記憶體大小；巢狀成員前進與配置共用。 */
static ULONG fixed_size(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING f)
{
    BYTE c = f[0];
    if (is_scalar(c)) return scalar_layout(c).memory;
    ULONG size;
    switch (c) {
    case FC_RP: case FC_UP: case FC_OP: case FC_FP: case FC_IP: case FC_BYTE_COUNT_POINTER:
        return sizeof(void *);
    case FC_STRUCT: case FC_PSTRUCT: case FC_CSTRUCT: case FC_CPSTRUCT: case FC_CVSTRUCT: case FC_BOGUS_STRUCT:
    case FC_SMFARRAY: case FC_SMVARRAY:
        return fmt_u16(f + 2);
    case FC_LGFARRAY: case FC_LGVARRAY:
        return load_u32(f + 2);
    case FC_CARRAY: case FC_CVARRAY: case FC_C_CSTRING: case FC_C_WSTRING: case FC_C_SSTRING:
        return 0;
    case FC_BOGUS_ARRAY: {
        ArrayInfo a = array_info(msg, f);
        return a.conformance ? 0 : checked_product(a.fixed, a.element);
    }
    case FC_CSTRING: case FC_WSTRING:
        return checked_product(fmt_u16(f + 2), c == FC_WSTRING ? 2 : 1);
    case FC_SSTRING:
        return checked_product(fmt_u16(f + 2), f[1]);
    case FC_ENCAPSULATED_UNION: case FC_NON_ENCAPSULATED_UNION:
        union_arms(msg, f, &size);
        return size;
    case FC_USER_MARSHAL: case FC_TRANSMIT_AS: case FC_REPRESENT_AS: case FC_TRANSMIT_AS_PTR: case FC_REPRESENT_AS_PTR:
        return fmt_u16(f + 4);
    case FC_RANGE:
        return scalar_layout(f[1] & 0x0f).memory;
    }
    fault(RPC_X_BAD_STUB_DATA);
    return 0;
}

/* 還原前配置所需大小：一致性尾端的元素數取自目前線上位置的 MaxCount（尚未前進）。 */
static ULONG peek_flat_size(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING f)
{
    ULONG size = fixed_size(msg, f);
    PFORMAT_STRING tail = NULL;
    switch (f[0]) {
    case FC_CSTRUCT: case FC_CPSTRUCT: case FC_CVSTRUCT: tail = fmt_follow(f + 4); break;
    case FC_BOGUS_STRUCT: if (fmt_u16(f + 4)) tail = fmt_follow(f + 4); break;
    case FC_CARRAY: case FC_CVARRAY: case FC_C_CSTRING: case FC_C_WSTRING: case FC_C_SSTRING: tail = f; break;
    case FC_BOGUS_ARRAY: if (corr_present(f + 4)) tail = f; break;
    }
    if (tail) size = checked_sum(size, checked_product(peek_count(msg), array_info(msg, tail).element));
    return size;
}

/* ---- 指標 ---- */

/* 回傳是否需要表示 referent；*id 是線上的指標值。完整指標依階段旗標只表示第一次出現。 */
static BOOL pointer_id(MIDL_STUB_MESSAGE *msg, int op, PFORMAT_STRING desc, BYTE *value, ULONG *id)
{
    *id = 0;
    if (desc[0] == FC_FP) {
        if (!value) return FALSE;
        if (!msg->FullPtrXlatTables) { fault(RPC_X_BAD_STUB_DATA); return FALSE; }
        return !NdrFullPointerQueryPointer(msg->FullPtrXlatTables, value,
                                           op == NDR_SIZE ? PTR_BUF_SIZED : PTR_MARSHALLED, id);
    }
    if (!value) {
        if (desc[0] == FC_RP) fault(RPC_X_NULL_REF_POINTER);
        return FALSE;
    }
    *id = op == NDR_MARSHALL ? 0x20000u + 4u * ++msg->UniquePtrCount : 1;
    return TRUE;
}

static void pointer_free(MIDL_STUB_MESSAGE *msg, BYTE *value, PFORMAT_STRING desc);
static void ip_data(MIDL_STUB_MESSAGE *msg, int op, BYTE *slot, PFORMAT_STRING desc);
static void user_data(MIDL_STUB_MESSAGE *msg, int op, BYTE *object, PFORMAT_STRING f);

static void referent_out(MIDL_STUB_MESSAGE *msg, int op, BYTE *value, PFORMAT_STRING desc)
{
    void *queue = msg->pPointerQueueState;
    msg->pPointerQueueState = NULL;
    walk(msg, op, value, pointee_format(desc), FALSE);
    msg->pPointerQueueState = queue;
}

/* 還原 referent。完整指標先登錄配置位置再還原內容，自我參照的結構能找到自己。 */
static void pointer_in(MIDL_STUB_MESSAGE *msg, BYTE **slot, PFORMAT_STRING desc, ULONG id, BYTE must_alloc)
{
    if (desc[0] == FC_IP) {
        if (id) { ip_data(msg, NDR_UNMARSHALL, (BYTE *)slot, desc); return; }
        IUnknown *old = (IUnknown *)*slot;
        if (msg->IsClient && old) old->lpVtbl->Release(old);
        *slot = NULL;
        return;
    }
    if (desc[0] != FC_RP && !id) { *slot = NULL; return; }
    FULL_PTR_XLAT_TABLES *xlat = msg->FullPtrXlatTables;
    if (desc[0] == FC_FP) {
        void *known = NULL;
        if (!xlat) { fault(RPC_X_BAD_STUB_DATA); return; }
        if (NdrFullPointerQueryRefId(xlat, id, PTR_UNMARSHALLED, &known)) { *slot = known; return; }
    }
    PFORMAT_STRING target = pointee_format(desc);
    BYTE *memory = must_alloc ? NULL : *slot;
    if (!memory) memory = allocate_zeroed(msg, peek_flat_size(msg, target));
    *slot = memory;
    if (desc[0] == FC_FP) NdrFullPointerInsertRefId(xlat, id, memory);
    void *queue = msg->pPointerQueueState;
    msg->pPointerQueueState = NULL;
    walk(msg, NDR_UNMARSHALL, memory, target, FALSE);
    msg->pPointerQueueState = queue;
}

/* 記憶體大小與位元組序轉換只走訪線上資料。 */
static void pointer_skip(MIDL_STUB_MESSAGE *msg, int op, PFORMAT_STRING desc, ULONG id)
{
    if (desc[0] == FC_IP) { if (id) ip_data(msg, op, NULL, desc); return; }
    if (desc[0] != FC_RP && !id) return;
    if (desc[0] == FC_FP) {
        void *known = NULL;
        if (!msg->FullPtrXlatTables) { fault(RPC_X_BAD_STUB_DATA); return; }
        if (NdrFullPointerQueryRefId(msg->FullPtrXlatTables, id, op == NDR_MEMSIZE ? PTR_MEM_SIZED : PTR_CONVERTED,
                                     &known)) return;
    }
    if (op == NDR_MEMSIZE && (desc[1] & FC_POINTER_DEREF)) memory_add(msg, sizeof(void *), sizeof(void *));
    void *queue = msg->pPointerQueueState;
    msg->pPointerQueueState = NULL;
    walk(msg, op, NULL, pointee_format(desc), FALSE);
    msg->pPointerQueueState = queue;
}

static void referent(MIDL_STUB_MESSAGE *msg, int op, const Deferred *d)
{
    PFORMAT_STRING desc = d->format;
    if (desc[0] == FC_USER_MARSHAL) { user_data(msg, op, d->target, desc); return; }
    switch (op) {
    case NDR_SIZE: case NDR_MARSHALL:
        if (desc[0] == FC_IP) ip_data(msg, op, d->target, desc);
        else referent_out(msg, op, d->target, desc);
        break;
    case NDR_UNMARSHALL:
        pointer_in(msg, (BYTE **)d->target, desc, d->ref_id, FALSE);
        break;
    default:
        pointer_skip(msg, op, desc, d->ref_id);
        break;
    }
}

/* 頂層指標：參照指標沒有線上值，referent 緊接在指標之後。 */
static void pointer_top(MIDL_STUB_MESSAGE *msg, int op, BYTE *slot, PFORMAT_STRING desc, BYTE must_alloc)
{
    switch (op) {
    case NDR_SIZE: case NDR_MARSHALL: {
        BYTE *value = *(BYTE **)slot;
        ULONG id = 0;
        BOOL needs = pointer_id(msg, op, desc, value, &id);
        if (desc[0] != FC_RP) wire_put_ulong(msg, op, id);
        if (!needs) return;
        if (desc[0] == FC_IP) ip_data(msg, op, slot, desc);
        else referent_out(msg, op, value, desc);
        return;
    }
    case NDR_UNMARSHALL:
        pointer_in(msg, (BYTE **)slot, desc, desc[0] == FC_RP ? 1 : wire_get_ulong(msg, op), must_alloc);
        return;
    case NDR_FREE:
        pointer_free(msg, *(BYTE **)slot, desc);
        return;
    default:
        pointer_skip(msg, op, desc, desc[0] == FC_RP ? 1 : wire_get_ulong(msg, op));
        return;
    }
}

/* 建構型別內的指標：線上 4 位元組的指標值放在本體，referent 排入延後佇列。 */
static void pointer_member(MIDL_STUB_MESSAGE *msg, int op, BYTE *slot, PFORMAT_STRING desc)
{
    switch (op) {
    case NDR_FREE:
        pointer_free(msg, *(BYTE **)slot, desc);
        return;
    case NDR_SIZE: case NDR_MARSHALL: {
        BYTE *value = *(BYTE **)slot;
        ULONG id = 0;
        BOOL needs = pointer_id(msg, op, desc, value, &id);
        wire_put_ulong(msg, op, id);
        if (needs) queue_push(msg, desc, desc[0] == FC_IP ? slot : value, 0, NULL);
        return;
    }
    case NDR_UNMARSHALL:
        queue_push(msg, desc, slot, wire_get_ulong(msg, op), *(BYTE **)slot);
        return;
    default: {
        ULONG id = wire_get_ulong(msg, op);
        if (id || desc[0] == FC_RP) queue_push(msg, desc, NULL, id, NULL);
        return;
    }
    }
}

static void pointer_free(MIDL_STUB_MESSAGE *msg, BYTE *value, PFORMAT_STRING desc)
{
    if (!value) return;
    if (desc[0] == FC_IP) {
        ((IUnknown *)value)->lpVtbl->Release((IUnknown *)value);
        return;
    }
    if (desc[1] & FC_DONT_FREE) return;
    if (desc[0] == FC_FP && msg->FullPtrXlatTables && !NdrFullPointerFree(msg->FullPtrXlatTables, value)) return;
    void *queue = msg->pPointerQueueState;
    msg->pPointerQueueState = NULL;
    walk(msg, NDR_FREE, value, pointee_format(desc), FALSE);
    msg->pPointerQueueState = queue;
    if ((desc[1] & FC_ALLOCED_ON_STACK) || in_wire(msg, value) || !msg->pfnFree) return;
    msg->pfnFree(value);
}

/* ---- FC_PP 指標配置 ---- */

typedef struct {
    BYTE *memory, *body, *array;     /* 記憶體起點、本體與一致性部分在線上的位置 */
    ULONG array_start;               /* 一致性部分在結構記憶體內的位移 */
} LayoutBase;

static void layout_pointer(MIDL_STUB_MESSAGE *msg, int op, BYTE *slot, BYTE *wire, PFORMAT_STRING desc)
{
    switch (op) {
    case NDR_SIZE: case NDR_MARSHALL: {
        BYTE *value = *(BYTE **)slot;
        ULONG id = 0;
        BOOL needs = pointer_id(msg, op, desc, value, &id);
        if (op == NDR_MARSHALL) store_u32(wire, id);
        if (needs) queue_push(msg, desc, desc[0] == FC_IP ? slot : value, 0, NULL);
        break;
    }
    case NDR_UNMARSHALL:
        queue_push(msg, desc, slot, load_u32(wire), *(BYTE **)slot);
        break;
    case NDR_FREE:
        pointer_free(msg, *(BYTE **)slot, desc);
        break;
    default: {
        /* 本體的位元組序轉換已處理指標欄位。 */
        ULONG id = load_u32(wire);
        if (id || desc[0] == FC_RP) queue_push(msg, desc, NULL, id, NULL);
        break;
    }
    }
}

static void layout_walk(MIDL_STUB_MESSAGE *msg, int op, const LayoutBase *b, PFORMAT_STRING p)
{
    if (!p || *p != FC_PP) return;
    BOOL wire = op != NDR_SIZE && op != NDR_FREE;
    p += 2;
    while (*p != FC_END) {
        ULONG reps = 1, stride = 0, count = 1, shift = 0;
        BOOL variable = FALSE;
        switch (*p) {
        case FC_NO_REPEAT: p += 2; break;
        case FC_FIXED_REPEAT: reps = fmt_u16(p + 2); stride = fmt_u16(p + 4); count = fmt_u16(p + 8); p += 10; break;
        case FC_VARIABLE_REPEAT:
            variable = TRUE;
            reps = p[1] == FC_VARIABLE_OFFSET ? msg->ActualCount : (ULONG)msg->MaxCount;
            stride = fmt_u16(p + 2);
            if (p[1] == FC_VARIABLE_OFFSET) shift = checked_product(msg->Offset, stride);
            count = fmt_u16(p + 6);
            p += 8;
            break;
        default:
            fault(RPC_X_BAD_STUB_DATA);
            return;
        }
        for (ULONG i = 0; i < reps; ++i) {
            ULONG step = checked_product(i, stride);
            PFORMAT_STRING e = p;
            for (ULONG j = 0; j < count; ++j, e += 8) {
                BYTE *slot = b->memory + shift + step + fmt_s16(e);
                BYTE *at = NULL;
                if (wire) at = variable ? b->array + step + fmt_s16(e + 2) - b->array_start
                                        : b->body + step + fmt_s16(e + 2);
                layout_pointer(msg, op, slot, at, e + 4);
            }
        }
        p += count * 8;
    }
}

typedef struct {
    BYTE *memory, *wire;
    ULONG bytes;
} Segment;

/* 記憶體與線上表示相同的本體整段複製。還原時先記下既有指標與線上指標值，複製後放回既有指標，
 * 由延後處理決定沿用或配置。 */
static void copy_body(MIDL_STUB_MESSAGE *msg, int op, const Segment *segments, unsigned count,
                      const LayoutBase *base, PFORMAT_STRING layout)
{
    PointerQueue *q = msg->pPointerQueueState;
    ULONG first = q ? q->count : 0;
    if (op == NDR_MARSHALL)
        for (unsigned i = 0; i < count; ++i) RtlMoveMemory(segments[i].wire, segments[i].memory, segments[i].bytes);
    layout_walk(msg, op, base, layout);
    if (op != NDR_UNMARSHALL) return;
    for (unsigned i = 0; i < count; ++i) RtlMoveMemory(segments[i].memory, segments[i].wire, segments[i].bytes);
    if (q)
        for (ULONG i = first; i < q->count; ++i) *(BYTE **)q->entries[i].target = q->entries[i].old;
}

/* ---- 位元組序轉換（只在傳送端為大端整數時進行） ---- */

static void convert_object(MIDL_STUB_MESSAGE *msg, BYTE *at, PFORMAT_STRING t);

static void convert_members(MIDL_STUB_MESSAGE *msg, BYTE *body, PFORMAT_STRING m)
{
    ULONG offset = 0;
    for (;; ++m) {
        BYTE c = *m;
        switch (c) {
        case FC_END: return;
        case FC_PAD: break;
        case FC_ALIGNM2: offset = (offset + 1) & ~1u; break;
        case FC_ALIGNM4: offset = (offset + 3) & ~3u; break;
        case FC_ALIGNM8: offset = (offset + 7) & ~7u; break;
        case FC_POINTER: byte_swap(body + offset, 4); offset += 4; break;
        case FC_EMBEDDED_COMPLEX: {
            offset += m[1];
            PFORMAT_STRING t = fmt_follow(m + 2);
            convert_object(msg, body + offset, t);
            offset += fixed_size(msg, t);
            m += 3;
            break;
        }
        default:
            if (c >= FC_STRUCTPAD1 && c <= FC_STRUCTPAD7) { offset += c - FC_STRUCTPAD1 + 1u; break; }
            if (!is_scalar(c)) { fault(RPC_X_BAD_STUB_DATA); return; }
            byte_swap(body + offset, scalar_layout(c).wire);
            offset += scalar_layout(c).wire;
            break;
        }
    }
}

static void convert_elements(MIDL_STUB_MESSAGE *msg, BYTE *wire, ULONG bytes, PFORMAT_STRING e)
{
    ULONG size = e[0] == FC_EMBEDDED_COMPLEX ? element_size(msg, e) : is_scalar(e[0]) ? scalar_layout(e[0]).wire : 4;
    if (!size) return;
    for (ULONG at = 0; bytes - at >= size && at < bytes; at += size) {
        if (e[0] == FC_EMBEDDED_COMPLEX) convert_object(msg, wire + at + e[1], fmt_follow(e + 2));
        else byte_swap(wire + at, size);
    }
}

static void convert_object(MIDL_STUB_MESSAGE *msg, BYTE *at, PFORMAT_STRING t)
{
    if (is_scalar(t[0])) { byte_swap(at, scalar_layout(t[0]).wire); return; }
    switch (t[0]) {
    case FC_STRUCT: case FC_PSTRUCT:
        convert_members(msg, at, skip_layout(t + 4));
        return;
    case FC_SMFARRAY: case FC_LGFARRAY: {
        ArrayInfo a = array_info(msg, t);
        convert_elements(msg, at, a.fixed, a.element_format);
        return;
    }
    }
    fault(RPC_X_BAD_STUB_DATA);
}

/* ---- 純量 ---- */

static void scalar_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, BYTE type, BOOL embedded)
{
    ScalarLayout layout = scalar_layout(type);
    if (!layout.wire) { fault(RPC_X_BAD_STUB_DATA); return; }
    switch (op) {
    case NDR_SIZE:
        wire_take(msg, op, layout.wire, layout.wire);
        break;
    case NDR_MARSHALL:
        /* [ignore] 指標以空指標表示。 */
        if (type == FC_IGNORE) wire_put_ulong(msg, op, 0);
        else NdrSimpleTypeMarshall(msg, memory, type);
        break;
    case NDR_UNMARSHALL:
        if (type == FC_IGNORE) {
            wire_take(msg, op, 4, 4);
            *(void **)memory = NULL;
        } else NdrSimpleTypeUnmarshall(msg, memory, type);
        break;
    case NDR_MEMSIZE:
        wire_take(msg, op, layout.wire, layout.wire);
        if (!embedded) memory_add(msg, layout.memory, layout.memory);
        break;
    case NDR_CONVERT: {
        BYTE *p = wire_take(msg, op, layout.wire, layout.wire);
        if (p) byte_swap(p, layout.wire);
        break;
    }
    }
}

/* ---- 結構 ---- */

/* 一致性計數：頂層與 referent 放在本體之前；巢狀時已由最外層結構前置（hoisted）。 */
static ULONG conformance_prefix(MIDL_STUB_MESSAGE *msg, int op, BYTE *array, PFORMAT_STRING corr, BOOL hoisted)
{
    PointerQueue *q = msg->pPointerQueueState;
    ULONG count;
    switch (op) {
    case NDR_SIZE: case NDR_MARSHALL: case NDR_FREE:
        count = corr_count(msg, corr, array);
        if (!hoisted && op != NDR_FREE) wire_put_ulong(msg, op, count);
        break;
    default:
        if (hoisted) count = q ? q->hoisted : (ULONG)msg->MaxCount;
        else count = wire_get_ulong(msg, op);
        if (op == NDR_UNMARSHALL) corr_validate(msg, corr, array, count);
        break;
    }
    if (q && !hoisted) q->hoisted = count;
    msg->MaxCount = count;
    return count;
}

/* 結構尾端的一致性字串：沒有 size_is 時容量是含結尾的長度。 */
static ULONG string_conformance(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, ConformantString spec, BOOL hoisted)
{
    if (spec.correlation) return conformance_prefix(msg, op, memory, spec.correlation, hoisted);
    PointerQueue *q = msg->pPointerQueueState;
    ULONG count;
    if (op == NDR_SIZE || op == NDR_MARSHALL || op == NDR_FREE) {
        count = string_count((FixedString){UINT32_MAX / spec.width, spec.width}, memory);
        check_string_range(spec.range, count);
        if (!hoisted && op != NDR_FREE) wire_put_ulong(msg, op, count);
    } else count = hoisted ? (q ? q->hoisted : (ULONG)msg->MaxCount) : wire_get_ulong(msg, op);
    if (q && !hoisted) q->hoisted = count;
    msg->MaxCount = count;
    return count;
}

static ULONG tail_conformance(MIDL_STUB_MESSAGE *msg, int op, BYTE *array, PFORMAT_STRING f, BOOL hoisted)
{
    ArrayInfo a = array_info(msg, f);
    if (a.kind == 2) return string_conformance(msg, op, array, a.string, hoisted);
    if (!a.conformance) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    return conformance_prefix(msg, op, array, a.conformance, hoisted);
}

static void variance_counts(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING corr, ULONG max,
                            ULONG *offset, ULONG *actual)
{
    switch (op) {
    case NDR_SIZE: case NDR_MARSHALL: case NDR_FREE:
        *offset = 0;
        *actual = corr_count(msg, corr, memory);
        if (*actual > max) { fault(RPC_S_INVALID_BOUND); return; }
        if (op != NDR_FREE) { wire_put_ulong(msg, op, 0); wire_put_ulong(msg, op, *actual); }
        break;
    default:
        *offset = wire_get_ulong(msg, op);
        *actual = wire_get_ulong(msg, op);
        if (*offset > max || *actual > max - *offset) { fault(RPC_S_INVALID_BOUND); return; }
        if (op == NDR_UNMARSHALL) corr_validate(msg, corr, memory, *actual);
        break;
    }
    msg->Offset = *offset;
    msg->ActualCount = *actual;
}

/* 一致性字串的變動部分：位移固定為 0，實際長度含結尾。 */
static void string_tail(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, ConformantString spec, ULONG max)
{
    ULONG count = max;
    switch (op) {
    case NDR_FREE: return;
    case NDR_SIZE: case NDR_MARSHALL:
        count = string_count((FixedString){max, spec.width}, memory);
        wire_put_ulong(msg, op, 0);
        wire_put_ulong(msg, op, count);
        break;
    default:
        if (wire_get_ulong(msg, op)) { fault(RPC_S_INVALID_BOUND); return; }
        count = wire_get_ulong(msg, op);
        if (!count || count > max) { fault(RPC_S_INVALID_BOUND); return; }
        break;
    }
    msg->Offset = 0;
    msg->ActualCount = count;
    ULONG bytes = checked_product(count, spec.width);
    BYTE *wire = wire_take(msg, op, 1, bytes);
    if (!wire) return;
    switch (op) {
    case NDR_MARSHALL: RtlMoveMemory(wire, memory, bytes); break;
    case NDR_UNMARSHALL:
        if (!string_terminator(wire + bytes - spec.width, spec.width)) { fault(RPC_X_BAD_STUB_DATA); return; }
        RtlMoveMemory(memory, wire, bytes);
        break;
    case NDR_CONVERT:
        if (spec.width == 2) for (ULONG i = 0; i < bytes; i += 2) byte_swap(wire + i, 2);
        break;
    }
}

static void element_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING e)
{
    if (e[0] == FC_EMBEDDED_COMPLEX) walk(msg, op, memory + e[1], fmt_follow(e + 2), TRUE);
    else if (e[0] >= FC_RP && e[0] <= FC_FP) pointer_member(msg, op, memory, e);
    else if (is_scalar(e[0])) scalar_walk(msg, op, memory, e[0], TRUE);
    else fault(RPC_X_BAD_STUB_DATA);
}

/* 陣列的變動計數與元素；一致性計數由呼叫端處理。 */
static void array_body(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, const ArrayInfo *a, ULONG max)
{
    if (a->kind == 2) { string_tail(msg, op, memory, a->string, max); return; }
    ULONG offset = 0, actual = max;
    msg->MaxCount = max;
    if (a->variance) variance_counts(msg, op, memory, a->variance, max, &offset, &actual);
    else { msg->Offset = 0; msg->ActualCount = max; }
    BYTE *first = memory + checked_product(offset, a->element);
    if (a->kind == 1) {
        wire_take(msg, op, a->align, 0);
        for (ULONG i = 0; i < actual; ++i) element_walk(msg, op, first + i * a->element, a->element_format);
        return;
    }
    ULONG bytes = checked_product(actual, a->element);
    BYTE *wire = wire_take(msg, op, a->align, bytes);
    Segment segment = {first, wire, bytes};
    LayoutBase base = {memory, wire, wire, 0};
    copy_body(msg, op, &segment, 1, &base, a->layout);
    if (op == NDR_CONVERT && wire) convert_elements(msg, wire, bytes, a->element_format);
}

static void array_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    ArrayInfo a = array_info(msg, f);
    QueueScope scope;
    scope_open(msg, &scope);
    ULONG max = a.fixed;
    if (a.conformance) max = conformance_prefix(msg, op, memory, a.conformance, FALSE);
    if (op == NDR_MEMSIZE && !embedded) memory_add(msg, a.align, checked_product(max, a.element));
    array_body(msg, op, memory, &a, max);
    scope_close(msg, op, &scope);
}

/* 單獨出現的一致性字串沿用既有的完整檢查；轉換時才在此處理。 */
static void conformant_string_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f)
{
    switch (op) {
    case NDR_SIZE: NdrConformantStringBufferSize(msg, memory, f); break;
    case NDR_MARSHALL: NdrConformantStringMarshall(msg, memory, f); break;
    case NDR_UNMARSHALL: NdrConformantStringUnmarshall(msg, &memory, f, 0); break;
    case NDR_MEMSIZE: NdrConformantStringMemorySize(msg, f); break;
    case NDR_CONVERT: {
        ConformantString spec = conformant_string(msg, f);
        string_tail(msg, op, NULL, spec, wire_get_ulong(msg, op));
        break;
    }
    }
}

static void fixed_string_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    switch (op) {
    case NDR_SIZE: NdrNonConformantStringBufferSize(msg, memory, f); break;
    case NDR_MARSHALL: NdrNonConformantStringMarshall(msg, memory, f); break;
    case NDR_UNMARSHALL: NdrNonConformantStringUnmarshall(msg, &memory, f, 0); break;
    case NDR_MEMSIZE:
        if (embedded) { ULONG saved = msg->MemorySize; NdrNonConformantStringMemorySize(msg, f); msg->MemorySize = saved; }
        else NdrNonConformantStringMemorySize(msg, f);
        break;
    case NDR_CONVERT: {
        FixedString spec = fixed_string(f);
        if (wire_get_ulong(msg, op)) { fault(RPC_S_INVALID_BOUND); return; }
        ULONG count = wire_get_ulong(msg, op);
        if (count > spec.capacity) { fault(RPC_S_INVALID_BOUND); return; }
        BYTE *wire = wire_take(msg, op, 1, checked_product(count, spec.width));
        if (wire && spec.width == 2) for (ULONG i = 0; i < count; ++i) byte_swap(wire + 2 * i, 2);
        break;
    }
    }
}

static void simple_struct(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    unsigned align = f[1] + 1u;
    ULONG size = fmt_u16(f + 2);
    BYTE *saved = msg->Memory;
    msg->Memory = memory;
    QueueScope scope;
    scope_open(msg, &scope);
    if (op == NDR_MEMSIZE && !embedded) memory_add(msg, align, size);
    BYTE *wire = wire_take(msg, op, align, size);
    Segment segment = {memory, wire, size};
    LayoutBase base = {memory, wire, wire, 0};
    copy_body(msg, op, &segment, 1, &base, f + 4);
    if (op == NDR_CONVERT && wire) convert_members(msg, wire, skip_layout(f + 4));
    scope_close(msg, op, &scope);
    msg->Memory = saved;
}

/* FC_CSTRUCT／FC_CPSTRUCT：結構與一致性陣列在記憶體與線上都連續；FC_CVSTRUCT 的陣列前另有變動計數。 */
static void conformant_struct(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    unsigned align = f[1] + 1u;
    ULONG size = fmt_u16(f + 2);
    PFORMAT_STRING array = fmt_follow(f + 4);
    PFORMAT_STRING layout = f + 6;
    ArrayInfo a = array_info(msg, array);
    if (f[0] != FC_CVSTRUCT && array[0] != FC_CARRAY) { fault(RPC_X_BAD_STUB_DATA); return; }
    BYTE *saved = msg->Memory;
    msg->Memory = memory;
    QueueScope scope;
    scope_open(msg, &scope);
    BYTE *tail = memory + size;
    ULONG max = tail_conformance(msg, op, tail, array, embedded);
    if (op == NDR_MEMSIZE && !embedded) memory_add(msg, align, checked_sum(size, checked_product(max, a.element)));
    PFORMAT_STRING members = skip_layout(layout);
    if (f[0] != FC_CVSTRUCT) {
        msg->Offset = 0;
        msg->ActualCount = max;
        ULONG total = checked_sum(size, checked_product(max, a.element));
        BYTE *wire = wire_take(msg, op, align, total);
        Segment segment = {memory, wire, total};
        LayoutBase base = {memory, wire, wire ? wire + size : NULL, size};
        copy_body(msg, op, &segment, 1, &base, layout);
        if (op == NDR_CONVERT && wire) {
            convert_members(msg, wire, members);
            convert_elements(msg, wire + size, max * a.element, a.element_format);
        }
    } else {
        BYTE *body = wire_take(msg, op, align, size);
        ULONG offset = 0, actual = max;
        if (a.kind == 2) {
            /* 字串尾端：先處理本體，再表示字串的變動部分。 */
            Segment segment = {memory, body, size};
            LayoutBase base = {memory, body, body, size};
            copy_body(msg, op, &segment, 1, &base, layout);
            if (op == NDR_CONVERT && body) convert_members(msg, body, members);
            string_tail(msg, op, tail, a.string, max);
        } else {
            if (!a.variance) { fault(RPC_X_BAD_STUB_DATA); return; }
            variance_counts(msg, op, tail, a.variance, max, &offset, &actual);
            ULONG bytes = checked_product(actual, a.element);
            BYTE *elements = wire_take(msg, op, a.align, bytes);
            Segment segments[2] = {{memory, body, size}, {tail + checked_product(offset, a.element), elements, bytes}};
            LayoutBase base = {memory, body, elements, size};
            copy_body(msg, op, segments, 2, &base, layout);
            if (op == NDR_CONVERT && body) {
                convert_members(msg, body, members);
                convert_elements(msg, elements, bytes, a.element_format);
            }
        }
    }
    scope_close(msg, op, &scope);
    msg->Memory = saved;
}

/* FC_BOGUS_STRUCT 成員：記憶體位移只依格式字串的對齊與填充字元前進。 */
static void members(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING m, PFORMAT_STRING pointers)
{
    for (;; ++m) {
        BYTE c = *m;
        switch (c) {
        case FC_END: return;
        case FC_PAD: break;
        case FC_ALIGNM2: memory = (BYTE *)(((uintptr_t)memory + 1) & ~(uintptr_t)1); break;
        case FC_ALIGNM4: memory = (BYTE *)(((uintptr_t)memory + 3) & ~(uintptr_t)3); break;
        case FC_ALIGNM8: memory = (BYTE *)(((uintptr_t)memory + 7) & ~(uintptr_t)7); break;
        case FC_POINTER:
            if (!pointers) { fault(RPC_X_BAD_STUB_DATA); return; }
            pointer_member(msg, op, memory, pointers);
            pointers += 4;
            memory += sizeof(void *);
            break;
        case FC_RP: case FC_UP: case FC_OP: case FC_FP:
            pointer_member(msg, op, memory, m);
            memory += sizeof(void *);
            m += 3;
            break;
        case FC_EMBEDDED_COMPLEX: {
            memory += m[1];
            PFORMAT_STRING t = fmt_follow(m + 2);
            walk(msg, op, memory, t, TRUE);
            memory += fixed_size(msg, t);
            m += 3;
            break;
        }
        default:
            if (c >= FC_STRUCTPAD1 && c <= FC_STRUCTPAD7) { memory += c - FC_STRUCTPAD1 + 1u; break; }
            if (!is_scalar(c)) { fault(RPC_X_BAD_STUB_DATA); return; }
            scalar_walk(msg, op, memory, c, TRUE);
            memory += scalar_layout(c).memory;
            break;
        }
    }
}

static void bogus_struct(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    unsigned align = f[1] + 1u;
    ULONG size = fmt_u16(f + 2);
    PFORMAT_STRING array = fmt_u16(f + 4) ? fmt_follow(f + 4) : NULL;
    PFORMAT_STRING pointers = fmt_u16(f + 6) ? fmt_follow(f + 6) : NULL;
    BYTE *saved = msg->Memory;
    msg->Memory = memory;
    QueueScope scope;
    scope_open(msg, &scope);
    ULONG max = 0;
    ArrayInfo a = {0};
    if (array) {
        a = array_info(msg, array);
        max = tail_conformance(msg, op, memory + size, array, embedded);
    }
    if (op == NDR_MEMSIZE && !embedded) memory_add(msg, align, checked_sum(size, checked_product(max, a.element)));
    wire_take(msg, op, align, 0);
    members(msg, op, memory, f + 8, pointers);
    if (array) array_body(msg, op, memory + size, &a, max);
    scope_close(msg, op, &scope);
    msg->Memory = saved;
}

/* ---- union ---- */

static int64_t discriminant(BYTE type, const BYTE *p, BOOL wire)
{
    switch (type) {
    case FC_CHAR: case FC_BYTE: case FC_USMALL: return *p;
    case FC_SMALL: return (int8_t)*p;
    case FC_WCHAR: case FC_USHORT: { uint16_t v; __builtin_memcpy(&v, p, 2); return v; }
    case FC_SHORT: { int16_t v; __builtin_memcpy(&v, p, 2); return v; }
    case FC_ENUM16:
        if (wire) { int16_t v; __builtin_memcpy(&v, p, 2); return v; }
        /* 記憶體中的 enum16 佔 4 位元組。 */
        __attribute__((fallthrough));
    case FC_LONG: case FC_ENUM32: { int32_t v; __builtin_memcpy(&v, p, 4); return v; }
    case FC_ULONG: { uint32_t v; __builtin_memcpy(&v, p, 4); return v; }
    }
    fault(RPC_X_BAD_STUB_DATA);
    return 0;
}

/* 選取符合的分支欄位；沒有預設分支時以 RPC_S_INVALID_TAG 結束。 */
static PFORMAT_STRING union_arm(PFORMAT_STRING arms, int64_t value)
{
    unsigned count = fmt_u16(arms) & 0x0fff;
    PFORMAT_STRING a = arms + 2;
    for (unsigned i = 0; i < count; ++i, a += 6)
        if ((int32_t)load_u32(a) == (int32_t)value) return a + 4;
    if (fmt_u16(a) == 0xffff) { fault(RPC_S_INVALID_TAG); return NULL; }
    return a;
}

static void arm_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING arm)
{
    uint16_t v = fmt_u16(arm);
    if ((v & 0xff00) == 0x8000) { scalar_walk(msg, op, memory, (BYTE)v, TRUE); return; }
    if (!v) return;
    walk(msg, op, memory, arm + (int16_t)v, TRUE);
}

static int64_t wire_discriminant(MIDL_STUB_MESSAGE *msg, int op, BYTE type)
{
    ScalarLayout layout = scalar_layout(type);
    if (!layout.wire) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    BYTE *p = wire_take(msg, op, layout.wire, layout.wire);
    if (!p) return 0;
    if (op == NDR_CONVERT) byte_swap(p, layout.wire);
    return discriminant(type, p, TRUE);
}

static void union_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    ULONG size;
    PFORMAT_STRING arms = union_arms(msg, f, &size);
    BOOL encapsulated = f[0] == FC_ENCAPSULATED_UNION;
    BYTE type = encapsulated ? f[1] & 0x0f : f[1];
    unsigned increment = encapsulated ? f[1] >> 4 : 0;
    QueueScope scope;
    scope_open(msg, &scope);
    if (op == NDR_MEMSIZE && !embedded) memory_add(msg, increment ? increment : 1, size);
    if (encapsulated && increment && !(increment & (increment - 1))) wire_take(msg, op, increment, 0);
    int64_t value = 0;
    switch (op) {
    case NDR_SIZE: case NDR_MARSHALL: case NDR_FREE:
        if (encapsulated) value = discriminant(type, memory, FALSE);
        else value = corr_value(msg, f + 2, memory, FALSE);
        if (op == NDR_FREE) break;
        if (encapsulated) scalar_walk(msg, op, memory, type, TRUE);
        else {
            int64_t copy = value;
            BYTE bytes[8];
            __builtin_memcpy(bytes, &copy, sizeof(bytes));
            scalar_walk(msg, op, bytes, type, TRUE);
        }
        break;
    case NDR_UNMARSHALL:
        if (encapsulated) {
            scalar_walk(msg, op, memory, type, TRUE);
            value = discriminant(type, memory, FALSE);
        } else value = wire_discriminant(msg, op, type);
        break;
    default:
        value = wire_discriminant(msg, op, type);
        break;
    }
    PFORMAT_STRING arm = union_arm(arms, value);
    if (arm) arm_walk(msg, op, memory + increment, arm);
    scope_close(msg, op, &scope);
}

/* ---- transmit_as／represent_as ---- */

static void xmit_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    unsigned index = fmt_u16(f + 2);
    ULONG presented = fmt_u16(f + 4);
    PFORMAT_STRING transmitted = fmt_follow(f + 8);
    const XMIT_ROUTINE_QUINTUPLE *q = msg->StubDesc && msg->StubDesc->aXmitQuintuple ?
                                      &msg->StubDesc->aXmitQuintuple[index] : NULL;
    if (!q) { fault(RPC_X_BAD_STUB_DATA); return; }
    /* 傳送型別由轉換函式暫時配置，必須在本處完整處理（含 referent），不能延後到外層之後。 */
    void *queue = msg->pPointerQueueState;
    msg->pPointerQueueState = NULL;
    switch (op) {
    case NDR_SIZE: case NDR_MARSHALL: {
        msg->pPresentedType = memory;
        msg->pTransmitType = NULL;
        q->pfnTranslateToXmit(msg);
        BYTE *xmit = msg->pTransmitType;
        walk(msg, op, xmit, transmitted, FALSE);
        msg->pTransmitType = xmit;
        q->pfnFreeXmit(msg);
        break;
    }
    case NDR_UNMARSHALL: {
        BYTE *xmit = allocate_zeroed(msg, peek_flat_size(msg, transmitted));
        walk(msg, op, xmit, transmitted, FALSE);
        msg->pTransmitType = xmit;
        msg->pPresentedType = memory;
        q->pfnTranslateFromXmit(msg);
        walk(msg, NDR_FREE, xmit, transmitted, FALSE);
        if (msg->pfnFree) msg->pfnFree(xmit);
        msg->pTransmitType = NULL;
        break;
    }
    case NDR_MEMSIZE: {
        ULONG saved = msg->MemorySize;
        walk(msg, op, NULL, transmitted, FALSE);
        msg->MemorySize = saved;
        if (!embedded) memory_add(msg, 8, presented);
        break;
    }
    case NDR_CONVERT:
        walk(msg, op, NULL, transmitted, FALSE);
        break;
    case NDR_FREE:
        msg->pPresentedType = memory;
        q->pfnFreeInst(msg);
        break;
    }
    msg->pPointerQueueState = queue;
}

/* ---- user marshal ---- */

static void user_callback(MIDL_STUB_MESSAGE *msg, USER_MARSHAL_CB *cb, USER_MARSHAL_CB_TYPE type, PFORMAT_STRING f)
{
    ULONG rep = msg->RpcMsg ? msg->RpcMsg->DataRepresentation : NDR_LOCAL_DATA_REPRESENTATION;
    cb->Flags = (rep & 0xffffu) << 16 | (msg->dwDestContext & 0xffffu);
    cb->pStubMsg = msg;
    cb->pReserve = NULL;
    cb->Signature = ndr_user_callback_signature;
    cb->CBType = type;
    cb->pFormat = f;
    cb->pTypeFormat = fmt_follow(f + 8);
}

static const USER_MARSHAL_ROUTINE_QUADRUPLE *user_routines(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING f)
{
    if (!msg->StubDesc || !msg->StubDesc->aUserMarshalQuadruple) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    return &msg->StubDesc->aUserMarshalQuadruple[fmt_u16(f + 2)];
}

static BYTE *user_result(MIDL_STUB_MESSAGE *msg, BYTE *start, BYTE *end)
{
    uintptr_t limit = msg->BufferEnd ? (uintptr_t)msg->BufferEnd : UINTPTR_MAX;
    if (!end || end < start || (uintptr_t)end > limit) { fault(RPC_X_BAD_STUB_DATA); return start; }
    return end;
}

/* 使用者型別的資料。記憶體大小與轉換走訪格式中的傳送型別，不呼叫使用者函式（還原可能取用一次性的封送資料）。 */
static void user_data(MIDL_STUB_MESSAGE *msg, int op, BYTE *object, PFORMAT_STRING f)
{
    BOOL pointer = (f[1] & user_marshal_pointer) != 0;
    unsigned align = pointer ? 8 : (f[1] & 0x0f) + 1u;
    const USER_MARSHAL_ROUTINE_QUADRUPLE *q = user_routines(msg, f);
    USER_MARSHAL_CB cb;
    switch (op) {
    case NDR_SIZE: {
        wire_take(msg, op, align, 0);
        user_callback(msg, &cb, USER_MARSHAL_CB_BUFFER_SIZE, f);
        ULONG length = q->pfnBufferSize(&cb.Flags, msg->BufferLength, object);
        if (length < msg->BufferLength) { fault(RPC_X_BAD_STUB_DATA); return; }
        msg->BufferLength = length;
        break;
    }
    case NDR_MARSHALL: case NDR_UNMARSHALL: {
        BYTE *start = wire_take(msg, op, align, 0);
        user_callback(msg, &cb, op == NDR_MARSHALL ? USER_MARSHAL_CB_MARSHALL : USER_MARSHAL_CB_UNMARSHALL, f);
        BYTE *end = op == NDR_MARSHALL ? q->pfnMarshall(&cb.Flags, start, object)
                                       : q->pfnUnmarshall(&cb.Flags, start, object);
        msg->Buffer = user_result(msg, start, end);
        break;
    }
    case NDR_FREE:
        user_callback(msg, &cb, USER_MARSHAL_CB_FREE, f);
        q->pfnFree(&cb.Flags, object);
        break;
    default: {
        PFORMAT_STRING transmitted = fmt_follow(f + 8);
        ULONG saved = msg->MemorySize;
        wire_take(msg, op, align, 0);
        /* 指標型使用者型別的前置值即傳送型別的指標值，其後是 referent。 */
        if (pointer && pointer_type(transmitted[0]) && transmitted[0] != FC_IP)
            transmitted = pointee_format(transmitted);
        void *queue = msg->pPointerQueueState;
        msg->pPointerQueueState = NULL;
        walk(msg, op, NULL, transmitted, FALSE);
        msg->pPointerQueueState = queue;
        msg->MemorySize = saved;
        break;
    }
    }
}

static void user_marshal(MIDL_STUB_MESSAGE *msg, int op, BYTE *object, PFORMAT_STRING f, BOOL embedded)
{
    if (op == NDR_MEMSIZE && !embedded) memory_add(msg, (f[1] & 0x0f) + 1u, fmt_u16(f + 4));
    if ((f[1] & user_marshal_pointer) && op != NDR_FREE) {
        if (op == NDR_SIZE || op == NDR_MARSHALL) wire_put_ulong(msg, op, user_pointer_prefix);
        else if (wire_get_ulong(msg, op) != user_pointer_prefix) { fault(RPC_X_BAD_STUB_DATA); return; }
        if (embedded) { queue_push(msg, f, object, 0, NULL); return; }
    }
    user_data(msg, op, object, f);
}

/* ---- 介面指標（MInterfacePointer：MaxCount、ulCntData 與 OBJREF） ---- */

typedef struct {
    HRESULT (WINAPI *size_max)(ULONG *, REFIID, IUnknown *, DWORD, void *, DWORD);
    HRESULT (WINAPI *marshal)(IStream *, REFIID, IUnknown *, DWORD, void *, DWORD);
    HRESULT (WINAPI *unmarshal)(IStream *, REFIID, void **);
    HRESULT (WINAPI *create_stream)(HGLOBAL, BOOL, IStream **);
    HRESULT (WINAPI *hglobal)(IStream *, HGLOBAL *);
} ComEntries;

static ComEntries com_entries;
static INIT_ONCE com_once = INIT_ONCE_STATIC_INIT;

static void *module_proc(HMODULE module, const char *name)
{
    FARPROC proc = GetProcAddress(module, name);
    void *address;
    __builtin_memcpy(&address, &proc, sizeof(address));
    return address;
}

/* rpcrt4 不靜態依賴 ole32；第一次封送介面時才載入。 */
static BOOL CALLBACK load_com(PINIT_ONCE once, void *argument, void **context)
{
    (void)once; (void)argument; (void)context;
    HMODULE ole = LoadLibraryW(L"ole32.dll");
    if (!ole) return FALSE;
    com_entries.size_max = module_proc(ole, "CoGetMarshalSizeMax");
    com_entries.marshal = module_proc(ole, "CoMarshalInterface");
    com_entries.unmarshal = module_proc(ole, "CoUnmarshalInterface");
    com_entries.create_stream = module_proc(ole, "CreateStreamOnHGlobal");
    com_entries.hglobal = module_proc(ole, "GetHGlobalFromStream");
    return com_entries.size_max && com_entries.marshal && com_entries.unmarshal && com_entries.create_stream &&
           com_entries.hglobal;
}

static const ComEntries *com(void)
{
    if (!InitOnceExecuteOnce(&com_once, load_com, NULL, NULL)) { fault(RPC_S_INTERNAL_ERROR); return NULL; }
    return &com_entries;
}

static const IID *ip_iid(MIDL_STUB_MESSAGE *msg, BYTE *slot, PFORMAT_STRING desc)
{
    if (desc[1] == FC_CONSTANT_IID) return (const IID *)(desc + 2);
    const IID *iid = (const IID *)(ULONG_PTR)corr_value(msg, desc + 2, slot, TRUE);
    if (!iid) fault(RPC_X_BAD_STUB_DATA);
    return iid;
}

static void ip_data(MIDL_STUB_MESSAGE *msg, int op, BYTE *slot, PFORMAT_STRING desc)
{
    if (op == NDR_MEMSIZE || op == NDR_CONVERT) {
        ULONG max = wire_get_ulong(msg, op), size = wire_get_ulong(msg, op);
        if (max != size) { fault(RPC_X_BAD_STUB_DATA); return; }
        wire_take(msg, op, 1, size);
        return;
    }
    if (op == NDR_FREE) return;
    const ComEntries *c = com();
    const IID *iid = ip_iid(msg, slot, desc);
    IUnknown *unknown = *(IUnknown **)slot;
    HRESULT hr;
    if (op == NDR_SIZE) {
        ULONG size = 0;
        hr = c->size_max(&size, iid, unknown, msg->dwDestContext, msg->pvDestContext, MSHLFLAGS_NORMAL);
        if (FAILED(hr)) { fault((DWORD)hr); return; }
        wire_take(msg, op, 4, checked_sum(8, size));
        return;
    }
    IStream *stream = NULL;
    hr = c->create_stream(NULL, TRUE, &stream);
    if (FAILED(hr)) { fault((DWORD)hr); return; }
    if (op == NDR_MARSHALL) {
        hr = c->marshal(stream, iid, unknown, msg->dwDestContext, msg->pvDestContext, MSHLFLAGS_NORMAL);
        LARGE_INTEGER zero = {{0, 0}};
        ULARGE_INTEGER end = {{0, 0}};
        HGLOBAL global = NULL;
        if (SUCCEEDED(hr)) hr = stream->lpVtbl->Seek(stream, zero, STREAM_SEEK_CUR, &end);
        if (SUCCEEDED(hr)) hr = c->hglobal(stream, &global);
        if (SUCCEEDED(hr) && end.QuadPart > UINT32_MAX - 8u) hr = RPC_X_BAD_STUB_DATA;
        if (FAILED(hr)) { stream->lpVtbl->Release(stream); fault((DWORD)hr); return; }
        ULONG size = (ULONG)end.QuadPart;
        BYTE *wire = wire_take(msg, op, 4, size + 8u);
        const BYTE *data = GlobalLock(global);
        if (wire && data) {
            store_u32(wire, size);
            store_u32(wire + 4, size);
            RtlMoveMemory(wire + 8, data, size);
        }
        if (data) GlobalUnlock(global);
        stream->lpVtbl->Release(stream);
        if (!data) fault(RPC_S_OUT_OF_MEMORY);
        return;
    }
    ULONG max = wire_get_ulong(msg, op), size = wire_get_ulong(msg, op);
    BYTE *data = max == size ? wire_take(msg, op, 1, size) : NULL;
    if (!data) { stream->lpVtbl->Release(stream); fault(RPC_X_BAD_STUB_DATA); return; }
    LARGE_INTEGER zero = {{0, 0}};
    hr = stream->lpVtbl->Write(stream, data, size, NULL);
    if (SUCCEEDED(hr)) hr = stream->lpVtbl->Seek(stream, zero, STREAM_SEEK_SET, NULL);
    void *object = NULL;
    if (SUCCEEDED(hr)) hr = c->unmarshal(stream, iid, &object);
    stream->lpVtbl->Release(stream);
    if (FAILED(hr)) { fault((DWORD)hr); return; }
    /* 用戶端 [in,out] 介面指標換成伺服器傳回的物件前釋放原物件。 */
    if (msg->IsClient && unknown) unknown->lpVtbl->Release(unknown);
    *(void **)slot = object;
}

/* ---- 分派 ---- */

static void range_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    if (op == NDR_UNMARSHALL) NdrRangeUnmarshall(msg, &memory, f, 0);
    else scalar_walk(msg, op, memory, f[1] & 0x0f, embedded);
}

static void walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f, BOOL embedded)
{
    BYTE c = f[0];
    if (is_scalar(c)) { scalar_walk(msg, op, memory, c, embedded); return; }
    switch (c) {
    case FC_RP: case FC_UP: case FC_OP: case FC_FP: case FC_IP:
        if (embedded) pointer_member(msg, op, memory, f);
        else pointer_top(msg, op, memory, f, FALSE);
        return;
    case FC_STRUCT: case FC_PSTRUCT:
        simple_struct(msg, op, memory, f, embedded);
        return;
    case FC_CSTRUCT: case FC_CPSTRUCT: case FC_CVSTRUCT:
        conformant_struct(msg, op, memory, f, embedded);
        return;
    case FC_BOGUS_STRUCT:
        bogus_struct(msg, op, memory, f, embedded);
        return;
    case FC_SMFARRAY: case FC_LGFARRAY: case FC_CARRAY: case FC_CVARRAY: case FC_SMVARRAY: case FC_LGVARRAY:
    case FC_BOGUS_ARRAY:
        array_walk(msg, op, memory, f, embedded);
        return;
    case FC_C_CSTRING: case FC_C_WSTRING: case FC_C_SSTRING:
        conformant_string_walk(msg, op, memory, f);
        return;
    case FC_CSTRING: case FC_WSTRING: case FC_SSTRING:
        fixed_string_walk(msg, op, memory, f, embedded);
        return;
    case FC_ENCAPSULATED_UNION: case FC_NON_ENCAPSULATED_UNION:
        union_walk(msg, op, memory, f, embedded);
        return;
    case FC_TRANSMIT_AS: case FC_REPRESENT_AS: case FC_TRANSMIT_AS_PTR: case FC_REPRESENT_AS_PTR:
        xmit_walk(msg, op, memory, f, embedded);
        return;
    case FC_USER_MARSHAL:
        user_marshal(msg, op, memory, f, embedded);
        return;
    case FC_RANGE:
        range_walk(msg, op, memory, f, embedded);
        return;
    }
    fault(RPC_X_BAD_STUB_DATA);
}

/* ---- 公開入口 ---- */

static void public_walk(MIDL_STUB_MESSAGE *msg, int op, BYTE *memory, PFORMAT_STRING f)
{
    if (!msg || !f) { fault(RPC_X_BAD_STUB_DATA); return; }
    msg->pPointerQueueState = NULL;
    if (pointer_type(f[0])) {
        BYTE *value = memory;
        walk(msg, op, (BYTE *)&value, f, FALSE);
    } else walk(msg, op, memory, f, FALSE);
}

static void public_unmarshall(MIDL_STUB_MESSAGE *msg, BYTE **slot, PFORMAT_STRING f, BYTE must_alloc)
{
    if (!msg || !f || !slot) { fault(RPC_X_BAD_STUB_DATA); return; }
    msg->pPointerQueueState = NULL;
    if (pointer_type(f[0])) { pointer_top(msg, NDR_UNMARSHALL, (BYTE *)slot, f, must_alloc); return; }
    BYTE *memory = *slot;
    if (must_alloc || !memory) {
        memory = allocate_zeroed(msg, peek_flat_size(msg, f));
        *slot = memory;
    }
    walk(msg, NDR_UNMARSHALL, memory, f, FALSE);
}

static void check_format(PFORMAT_STRING f, const BYTE *allowed, unsigned count)
{
    if (f)
        for (unsigned i = 0; i < count; ++i)
            if (f[0] == allowed[i]) return;
    fault(RPC_X_BAD_STUB_DATA);
}

#define NDR_TYPE_FAMILY(Name, ...)                                                                              \
    static void check_##Name(PFORMAT_STRING f)                                                                 \
    {                                                                                                          \
        static const BYTE allowed[] = {__VA_ARGS__};                                                           \
        check_format(f, allowed, sizeof(allowed));                                                             \
    }                                                                                                          \
    void RPC_ENTRY Ndr##Name##BufferSize(PMIDL_STUB_MESSAGE msg, unsigned char *memory, PFORMAT_STRING f)      \
    {                                                                                                          \
        check_##Name(f);                                                                                       \
        public_walk(msg, NDR_SIZE, memory, f);                                                                 \
    }                                                                                                          \
    unsigned char *RPC_ENTRY Ndr##Name##Marshall(PMIDL_STUB_MESSAGE msg, unsigned char *memory,                \
                                                 PFORMAT_STRING f)                                             \
    {                                                                                                          \
        check_##Name(f);                                                                                       \
        public_walk(msg, NDR_MARSHALL, memory, f);                                                             \
        return NULL;                                                                                           \
    }                                                                                                          \
    unsigned char *RPC_ENTRY Ndr##Name##Unmarshall(PMIDL_STUB_MESSAGE msg, unsigned char **memory,             \
                                                   PFORMAT_STRING f, unsigned char must_alloc)                 \
    {                                                                                                          \
        check_##Name(f);                                                                                       \
        public_unmarshall(msg, memory, f, must_alloc);                                                         \
        return NULL;                                                                                           \
    }                                                                                                          \
    void RPC_ENTRY Ndr##Name##Free(PMIDL_STUB_MESSAGE msg, unsigned char *memory, PFORMAT_STRING f)            \
    {                                                                                                          \
        check_##Name(f);                                                                                       \
        public_walk(msg, NDR_FREE, memory, f);                                                                 \
    }

#define NDR_TYPE_MEMORY_SIZE(Name)                                                                             \
    ULONG RPC_ENTRY Ndr##Name##MemorySize(PMIDL_STUB_MESSAGE msg, PFORMAT_STRING f)                            \
    {                                                                                                          \
        check_##Name(f);                                                                                       \
        public_walk(msg, NDR_MEMSIZE, NULL, f);                                                                \
        return msg->MemorySize;                                                                                \
    }

NDR_TYPE_FAMILY(Pointer, FC_RP, FC_UP, FC_OP, FC_FP)
NDR_TYPE_MEMORY_SIZE(Pointer)
NDR_TYPE_FAMILY(SimpleStruct, FC_STRUCT, FC_PSTRUCT)
NDR_TYPE_MEMORY_SIZE(SimpleStruct)
NDR_TYPE_FAMILY(ConformantStruct, FC_CSTRUCT, FC_CPSTRUCT)
NDR_TYPE_MEMORY_SIZE(ConformantStruct)
NDR_TYPE_FAMILY(ConformantVaryingStruct, FC_CVSTRUCT)
NDR_TYPE_MEMORY_SIZE(ConformantVaryingStruct)
NDR_TYPE_FAMILY(ComplexStruct, FC_BOGUS_STRUCT)
NDR_TYPE_MEMORY_SIZE(ComplexStruct)
NDR_TYPE_FAMILY(FixedArray, FC_SMFARRAY, FC_LGFARRAY)
NDR_TYPE_MEMORY_SIZE(FixedArray)
NDR_TYPE_FAMILY(ConformantArray, FC_CARRAY)
NDR_TYPE_MEMORY_SIZE(ConformantArray)
NDR_TYPE_FAMILY(ConformantVaryingArray, FC_CVARRAY)
NDR_TYPE_MEMORY_SIZE(ConformantVaryingArray)
NDR_TYPE_FAMILY(VaryingArray, FC_SMVARRAY, FC_LGVARRAY)
NDR_TYPE_MEMORY_SIZE(VaryingArray)
NDR_TYPE_FAMILY(ComplexArray, FC_BOGUS_ARRAY)
NDR_TYPE_MEMORY_SIZE(ComplexArray)
NDR_TYPE_FAMILY(EncapsulatedUnion, FC_ENCAPSULATED_UNION)
NDR_TYPE_MEMORY_SIZE(EncapsulatedUnion)
NDR_TYPE_FAMILY(NonEncapsulatedUnion, FC_NON_ENCAPSULATED_UNION)
NDR_TYPE_MEMORY_SIZE(NonEncapsulatedUnion)
NDR_TYPE_FAMILY(XmitOrRepAs, FC_TRANSMIT_AS, FC_REPRESENT_AS, FC_TRANSMIT_AS_PTR, FC_REPRESENT_AS_PTR)
NDR_TYPE_MEMORY_SIZE(XmitOrRepAs)
NDR_TYPE_FAMILY(UserMarshal, FC_USER_MARSHAL)
NDR_TYPE_MEMORY_SIZE(UserMarshal)
NDR_TYPE_FAMILY(InterfacePointer, FC_IP)
NDR_TYPE_MEMORY_SIZE(InterfacePointer)

/* [byte_count] 是頂層 [out] 參照指標：沒有線上指標值，用戶端以參數指定的位元組數配置接收區。 */
static PFORMAT_STRING byte_count_target(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING f)
{
    if (!msg || !f || f[0] != FC_BYTE_COUNT_POINTER) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    return f[1] != FC_PAD ? f + 1 : fmt_follow(f + 2 + corr_bytes(msg));
}

void RPC_ENTRY NdrByteCountPointerBufferSize(PMIDL_STUB_MESSAGE msg, unsigned char *memory, PFORMAT_STRING f)
{
    PFORMAT_STRING target = byte_count_target(msg, f);
    msg->pPointerQueueState = NULL;
    if (memory) walk(msg, NDR_SIZE, memory, target, FALSE);
}

unsigned char *RPC_ENTRY NdrByteCountPointerMarshall(PMIDL_STUB_MESSAGE msg, unsigned char *memory, PFORMAT_STRING f)
{
    PFORMAT_STRING target = byte_count_target(msg, f);
    msg->pPointerQueueState = NULL;
    if (!memory) { fault(RPC_X_NULL_REF_POINTER); return NULL; }
    walk(msg, NDR_MARSHALL, memory, target, FALSE);
    return NULL;
}

unsigned char *RPC_ENTRY NdrByteCountPointerUnmarshall(PMIDL_STUB_MESSAGE msg, unsigned char **memory,
                                                        PFORMAT_STRING f, unsigned char must_alloc)
{
    PFORMAT_STRING target = byte_count_target(msg, f);
    if (!memory) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    msg->pPointerQueueState = NULL;
    int64_t bytes = corr_value(msg, f + 2, *memory, FALSE);
    if (bytes < 0 || bytes > UINT32_MAX || (ULONG)bytes < peek_flat_size(msg, target)) {
        fault(RPC_X_BAD_STUB_DATA); return NULL;
    }
    if (must_alloc || !*memory) *memory = allocate_zeroed(msg, (ULONG)bytes);
    walk(msg, NDR_UNMARSHALL, *memory, target, FALSE);
    return NULL;
}

void RPC_ENTRY NdrByteCountPointerFree(PMIDL_STUB_MESSAGE msg, unsigned char *memory, PFORMAT_STRING f)
{
    PFORMAT_STRING target = byte_count_target(msg, f);
    if (!memory) return;
    msg->pPointerQueueState = NULL;
    walk(msg, NDR_FREE, memory, target, FALSE);
    if (!in_wire(msg, memory) && msg->pfnFree) msg->pfnFree(memory);
}

/* 用戶端呼叫失敗時清除 [out] 參數：釋放已還原的內嵌資料並清零 referent，參數本身由呼叫端擁有。 */
void RPC_ENTRY NdrClearOutParameters(PMIDL_STUB_MESSAGE msg, PFORMAT_STRING f, void *argument)
{
    if (!msg || !f || !argument) return;
    if (f[0] < FC_RP || f[0] > FC_FP) { fault(RPC_X_BAD_STUB_DATA); return; }
    msg->pPointerQueueState = NULL;
    PFORMAT_STRING target = pointee_format(f);
    BYTE *memory = argument;
    walk(msg, NDR_FREE, memory, target, FALSE);
    ULONG size = fixed_size(msg, target);
    PFORMAT_STRING tail = NULL;
    switch (target[0]) {
    case FC_CSTRUCT: case FC_CPSTRUCT: case FC_CVSTRUCT: tail = fmt_follow(target + 4); break;
    case FC_BOGUS_STRUCT: if (fmt_u16(target + 4)) tail = fmt_follow(target + 4); break;
    case FC_CARRAY: case FC_CVARRAY: case FC_BOGUS_ARRAY: tail = target; break;
    }
    if (tail) {
        ArrayInfo a = array_info(msg, tail);
        if (a.conformance) size = checked_sum(size, checked_product(corr_count(msg, a.conformance, memory + size),
                                                                     a.element));
    }
    __builtin_memset(memory, 0, size);
}

void RPC_ENTRY NdrContextHandleSize(PMIDL_STUB_MESSAGE msg, unsigned char *memory, PFORMAT_STRING f)
{
    (void)memory;
    if (!msg || !f || f[0] != FC_BIND_CONTEXT) { fault(RPC_X_BAD_STUB_DATA); return; }
    wire_take(msg, NDR_SIZE, 4, 20);
}

void RPC_ENTRY NDRcopy(void *target, void *source, unsigned int size)
{
    RtlMoveMemory(target, source, size);
}

/* 使用者封送函式轉換單一純量：依 USER_MARSHAL_CB.Flags 高位字的傳送端資料表示調整整數位元組序。 */
unsigned char *RPC_ENTRY NdrUserMarshalSimpleTypeConvert(ULONG *flags, unsigned char *buffer, unsigned char type)
{
    ScalarLayout layout = scalar_layout(type);
    if (!flags || !buffer || !layout.wire || type == FC_IGNORE) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    ULONG rep = *flags >> 16;
    BYTE *at = (BYTE *)(((uintptr_t)buffer + layout.wire - 1u) & ~(uintptr_t)(layout.wire - 1u));
    /* 浮點只支援 IEEE；EBCDIC 字元沒有對應表。 */
    if (((rep >> 8) & 0xff) && (type == FC_FLOAT || type == FC_DOUBLE)) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    if ((rep & 0x0f) && (type == FC_CHAR || type == FC_WCHAR)) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    if ((rep & 0xf0) != NDR_LITTLE_ENDIAN) byte_swap(at, layout.wire);
    return at + layout.wire;
}
