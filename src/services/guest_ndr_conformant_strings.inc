/* NDR32 的字串以元素為單位。線上容量與實際傳送長度各占一個 DWORD。 */
typedef struct {
    BYTE width;
    PFORMAT_STRING correlation, range;
} ConformantString;

typedef struct {
    ULONG capacity, count, wire_bytes;
} StringExtent;

static ConformantString sized_string(const MIDL_STUB_MESSAGE *msg, BYTE width, PFORMAT_STRING corr)
{
    PFORMAT_STRING range = NULL;
    if (msg->CorrDespIncrement == 12) {
        /* 程序層的 HasRangeOnConformance 擴充每個描述元。各參數另有自己的 range 有效位元。 */
        BOOL has_range = (corr[4] & 0x10) != 0;
        if (has_range != ((corr[6]&1) != 0) ||
            (has_range && (int32_t)load_u32(corr+8) > (int32_t)load_u32(corr+12))) {
            fault(RPC_X_BAD_STUB_DATA);
            return (ConformantString){0};
        }
        if (has_range) range = corr+8;
    } else if (msg->CorrDespIncrement > 2) {
        fault(RPC_X_WRONG_STUB_VERSION);
        return (ConformantString){0};
    }
    if (load_u32(corr) == UINT32_MAX) corr = NULL; /* 只有字串長度範圍，沒有 size_is。 */
    if (corr && (msg->fHasNewCorrDesc || msg->CorrDespIncrement == 12) &&
        (corr[4] & (FC_SPLIT_CORRELATION|FC_IID_CORRELATION))) {
        fault(RPC_X_WRONG_STUB_VERSION);
        return (ConformantString){0};
    }
    return (ConformantString){width,corr,range};
}

static ConformantString conformant_string(const MIDL_STUB_MESSAGE *msg, PFORMAT_STRING format)
{
    if (format) {
        if (format[0] == FC_C_CSTRING || format[0] == FC_C_WSTRING) {
            BYTE width = format[0] == FC_C_WSTRING ? 2 : 1;
            if (format[1] == FC_PAD) return (ConformantString){width,NULL,NULL};
            if (format[1] == FC_STRING_SIZED) return sized_string(msg,width,format+2);
        }
        if (format[0] == FC_C_SSTRING && format[1]) {
            if (format[2] != FC_STRING_SIZED) return (ConformantString){format[1],NULL,NULL};
            if (format[3] == FC_PAD) return sized_string(msg,format[1],format+4);
        }
    }
    fault(RPC_X_BAD_STUB_DATA);
    return (ConformantString){0};
}

static ULONG checked_count(int64_t value)
{
    if (value < 0 || value > UINT32_MAX) {
        fault(RPC_S_INVALID_BOUND);
        return 0;
    }
    return (ULONG)value;
}

static ULONG pointer_count(ULONG_PTR value)
{
    if (value > UINT32_MAX) { fault(RPC_S_INVALID_BOUND); return 0; }
    return (ULONG)value;
}

/* 基底、欄位、間接參照都使用客體指標，回呼照樣在呼叫者的 ABI 上執行。 */
static ULONG string_capacity(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING corr, const BYTE *memory)
{
    unsigned kind = corr[0] & 0xf0, type = corr[0] & 15, op = corr[1];
    unsigned index = (unsigned)corr[2] | ((unsigned)corr[3] << 8);
    if (kind == FC_CONSTANT_CONFORMANCE) return index | (op << 16);
    const BYTE *base;
    switch (kind) {
    case FC_NORMAL_CONFORMANCE: base = memory; break;
    case FC_POINTER_CONFORMANCE: base = msg->Memory; break;
    case FC_TOP_LEVEL_CONFORMANCE:
    case FC_TOP_LEVEL_MULTID_CONFORMANCE:
        base = msg->StackTop;
        if (!base) return pointer_count(msg->MaxCount);  /* -Os stub 已填入容量 */
        break;
    default: fault(RPC_X_BAD_STUB_DATA); return 0;
    }
    if (!base) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    if (op == FC_CALLBACK) {
        if (!msg->StubDesc || !msg->StubDesc->apfnExprEval || !msg->StubDesc->apfnExprEval[index]) {
            fault(RPC_X_BAD_STUB_DATA); return 0;
        }
        BYTE *old_stack = msg->StackTop;
        ULONG_PTR old_count = msg->MaxCount;
        msg->StackTop = (BYTE *)base;
        msg->StubDesc->apfnExprEval[index](msg);
        ULONG_PTR evaluated = msg->MaxCount;
        msg->StackTop = old_stack;
        msg->MaxCount = old_count;
        return pointer_count(evaluated);
    }
    const BYTE *field = base + (int16_t)index;
    if (op == FC_DEREFERENCE) {
        __builtin_memcpy(&field, field, sizeof(field));
        if (!field) { fault(RPC_X_NULL_REF_POINTER); return 0; }
    }
    ScalarLayout layout = scalar_layout(type);
    BOOL signed_type = type == FC_LONG || type == FC_SHORT || type == FC_SMALL;
    if (!signed_type && type != FC_ULONG && type != FC_USHORT && type != FC_USMALL) {
        fault(RPC_X_BAD_STUB_DATA); return 0;
    }
    uint64_t bits = 0;
    copy_scalar((BYTE *)&bits, field, layout.memory);
    int64_t value = range_integer(bits, layout.memory, signed_type);
    switch (op) {
    case 0: case FC_DEREFERENCE: break;
    case FC_DIV_2: value /= 2; break;
    case FC_MULT_2: value *= 2; break;
    case FC_ADD_1: ++value; break;
    case FC_SUB_1: --value; break;
    default: fault(RPC_X_BAD_STUB_DATA); return 0;
    }
    return checked_count(value);
}

#include "guest_ndr_correlation.inc"

static ULONG string_bytes(ULONG elements, BYTE width)
{
    if (elements > UINT32_MAX / width) { fault(RPC_S_INVALID_BOUND); return 0; }
    return elements * width;
}

static StringExtent string_extent(ULONG capacity, ULONG count, BYTE width)
{
    (void)string_bytes(capacity,width);
    ULONG bytes = string_bytes(count,width);
    if (bytes > UINT32_MAX - 12u) { fault(RPC_X_BAD_STUB_DATA); return (StringExtent){0}; }
    return (StringExtent){capacity,count,12+bytes};
}

static void check_string_range(PFORMAT_STRING range, ULONG value)
{
    if (range && ((int64_t)value < (int32_t)load_u32(range) || (int64_t)value > (int32_t)load_u32(range+4)))
        fault(RPC_S_INVALID_BOUND);
}

/* 使用有上限的掃描，在讀到終止元素後立即停止。 */
static StringExtent source_extent(MIDL_STUB_MESSAGE *msg, ConformantString spec, BYTE *input)
{
    ULONG limit = spec.correlation ? string_capacity(msg,spec.correlation,input) : UINT32_MAX/spec.width;
    if (spec.correlation) check_string_range(spec.range,limit);
    else if (spec.range) {
        int32_t high = (int32_t)load_u32(spec.range+4);
        if (high < 1) { fault(RPC_S_INVALID_BOUND); return (StringExtent){0}; }
        if ((ULONG)high < limit) limit = (ULONG)high;
    }
    (void)string_bytes(limit,spec.width);
    ULONG count = string_count((FixedString){limit,spec.width},input);
    if (!spec.correlation) check_string_range(spec.range,count);
    return string_extent(spec.correlation ? limit : count,count,spec.width);
}

static void string_counts(MIDL_STUB_MESSAGE *msg, StringExtent extent)
{
    msg->MaxCount = extent.capacity;
    msg->ActualCount = extent.count;
    msg->Offset = 0;
}

void RPC_ENTRY NdrConformantStringBufferSize(MIDL_STUB_MESSAGE *msg, BYTE *input, PFORMAT_STRING format)
{
    ConformantString spec = conformant_string(msg,format);
    StringExtent extent = source_extent(msg,spec,input);
    ULONG padding = -msg->BufferLength & 3u;
    if ((uint64_t)msg->BufferLength + padding + extent.wire_bytes > UINT32_MAX) {
        fault(RPC_X_BAD_STUB_DATA); return;
    }
    msg->BufferLength += padding + extent.wire_bytes;
    string_counts(msg,extent);
}

BYTE *RPC_ENTRY NdrConformantStringMarshall(MIDL_STUB_MESSAGE *msg, BYTE *input, PFORMAT_STRING format)
{
    ConformantString spec = conformant_string(msg,format);
    StringExtent extent = source_extent(msg,spec,input);
    BYTE *header = wire_span(msg,4,extent.wire_bytes);
    if (!header) return NULL;
    RtlMoveMemory(header+12,input,extent.wire_bytes-12);
    clear_padding(msg->Buffer,header);
    store_u32(header,extent.capacity);
    store_u32(header+4,0);
    store_u32(header+8,extent.count);
    string_counts(msg,extent);
    msg->Buffer = header + extent.wire_bytes;
    return NULL;
}

static BYTE *conformant_payload(MIDL_STUB_MESSAGE *msg, ConformantString spec, StringExtent *result)
{
    BYTE *header = wire_span(msg,4,12);
    if (!header) return NULL;
    ULONG capacity = load_u32(header), count = load_u32(header+8);
    if (load_u32(header+4) || count > capacity || (!spec.correlation && count != capacity)) {
        fault(RPC_S_INVALID_BOUND); return NULL;
    }
    if (!count) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    check_string_range(spec.range,spec.correlation ? capacity : count);
    StringExtent extent = string_extent(capacity,count,spec.width);
    if (!wire_span(msg,4,extent.wire_bytes)) return NULL;
    if (!string_terminator(header+extent.wire_bytes-spec.width,spec.width)) {
        fault(RPC_X_BAD_STUB_DATA); return NULL;
    }
    *result = extent;
    return header;
}

ULONG RPC_ENTRY NdrConformantStringMemorySize(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING format)
{
    ConformantString spec = conformant_string(msg,format);
    StringExtent extent;
    BYTE *header = conformant_payload(msg,spec,&extent);
    if (!header) return 0;
    ULONG bytes = extent.capacity * spec.width;
    if (bytes > UINT32_MAX - msg->MemorySize) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    msg->MemorySize += bytes;
    string_counts(msg,extent);
    msg->Buffer = header + extent.wire_bytes;
    return msg->MemorySize;
}

/* 參數尚未解碼時先保留本次資料，等同一 stub 下一次驗證時才讀取參數。 */
static BOOL validate_string_capacity(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING corr, const BYTE *destination,
                                     ULONG capacity, CorrelationEntry **pending)
{
    if (!corr) return TRUE;
    if ((corr[0]&0xf0) != FC_CONSTANT_CONFORMANCE) {
        if (!msg->fHasNewCorrDesc && msg->CorrDespIncrement != 12) return TRUE;
        unsigned flags = corr[4];
        if (flags & FC_NOCHECK_CORRELATION) return TRUE;
        if (!(flags & FC_EARLY_CORRELATION)) {
            *pending = prepare_string_correlation(msg,corr,capacity);
            return *pending != NULL;
        }
    }
    if (string_capacity(msg,corr,destination) != capacity) {
        fault(RPC_S_INVALID_BOUND); return FALSE;
    }
    return TRUE;
}

BYTE *RPC_ENTRY NdrConformantStringUnmarshall(MIDL_STUB_MESSAGE *msg, BYTE **output, PFORMAT_STRING format,
                                              BYTE must_allocate)
{
    if (!output) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    ConformantString spec = conformant_string(msg,format);
    StringExtent extent;
    BYTE *header = conformant_payload(msg,spec,&extent);
    CorrelationEntry *pending = NULL;
    if (!header || !validate_string_capacity(msg,spec.correlation,*output,extent.capacity,&pending)) return NULL;
    BYTE *payload = header+12, *out = *output;
    if (!must_allocate && !msg->IsClient && !out && extent.count == extent.capacity) out = payload;
    else {
        if (must_allocate || !out) out = NdrAllocate(msg,extent.capacity*spec.width);
        if (!out) return NULL;
        RtlMoveMemory(out,payload,extent.wire_bytes-12);
    }
    if (pending) commit_string_correlation(pending,out);
    *output = out;
    string_counts(msg,extent);
    msg->Buffer = header + extent.wire_bytes;
    return NULL;
}
