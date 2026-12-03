/* 非相符字串由格式描述元限定容量。線上只傳送實際使用的元素及零結尾。 */
#undef RtlMoveMemory
DECLSPEC_IMPORT void NTAPI RtlMoveMemory(void *destination, const void *source, SIZE_T bytes);

typedef struct {
    ULONG capacity;
    BYTE width;
} FixedString;

static FixedString fixed_string(PFORMAT_STRING format)
{
    if (format) {
        BYTE type = format[0];
        BYTE width = type == FC_CSTRING ? 1 : type == FC_WSTRING ? 2 :
                     type == FC_SSTRING ? format[1] : 0;
        if (width) {
            ULONG capacity = (ULONG)format[2] | (ULONG)format[3] << 8;
            return (FixedString){capacity, width};
        }
    }
    fault(RPC_X_BAD_STUB_DATA);
    return (FixedString){0,0};
}

static BOOL string_terminator(const BYTE *element, BYTE width)
{
    for (unsigned i = 0; i < width; ++i)
        if (element[i]) return FALSE;
    return TRUE;
}

static ULONG string_count(FixedString spec, const BYTE *input)
{
    if (!input) { fault(RPC_X_NULL_REF_POINTER); return 0; }
    for (ULONG i = 0; i < spec.capacity; ++i)
        if (string_terminator(input + i * spec.width, spec.width)) return i + 1;
    fault(RPC_S_INVALID_BOUND);
    return 0;
}

void RPC_ENTRY NdrNonConformantStringBufferSize(MIDL_STUB_MESSAGE *msg, BYTE *input, PFORMAT_STRING format)
{
    FixedString spec = fixed_string(format);
    ULONG count = string_count(spec, input);
    if (!count) return;
    ULONG bytes = 8 + count * spec.width;
    ULONG padding = -msg->BufferLength & 3u;
    if (msg->BufferLength > UINT32_MAX - padding - bytes) { fault(RPC_X_BAD_STUB_DATA); return; }
    msg->BufferLength += padding + bytes;
    msg->ActualCount = count;
}

BYTE *RPC_ENTRY NdrNonConformantStringMarshall(MIDL_STUB_MESSAGE *msg, BYTE *input, PFORMAT_STRING format)
{
    FixedString spec = fixed_string(format);
    ULONG count = string_count(spec, input);
    if (!count) return NULL;
    ULONG size = count * spec.width;
    BYTE *header = wire_span(msg, 4, 8 + size);
    if (!header) return NULL;
    RtlMoveMemory(header + 8, input, size);
    clear_padding(msg->Buffer, header);
    store_u32(header, 0);
    store_u32(header + 4, count);
    msg->Offset = 0;
    msg->ActualCount = count;
    msg->Buffer = header + 8 + size;
    return NULL;
}

/* 驗證完整封包後才發布變動。寬字元與結構字串都要比對整個結尾元素。 */
static BYTE *fixed_string_payload(MIDL_STUB_MESSAGE *msg, FixedString spec, ULONG *count)
{
    BYTE *header = wire_span(msg, 4, 8);
    if (!header) return NULL;
    ULONG length = load_u32(header + 4);
    if (load_u32(header) || length > spec.capacity) { fault(RPC_S_INVALID_BOUND); return NULL; }
    if (!length) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    ULONG size = length * spec.width;
    if (!wire_span(msg, 4, 8 + size)) return NULL;
    BYTE *payload = header + 8;
    if (!string_terminator(payload + size - spec.width, spec.width)) {
        fault(RPC_X_BAD_STUB_DATA);
        return NULL;
    }
    *count = length;
    return payload;
}

static void consume_string(MIDL_STUB_MESSAGE *msg, BYTE *payload, ULONG count, BYTE width)
{
    msg->Offset = 0;
    msg->ActualCount = count;
    msg->Buffer = payload + count * width;
}

ULONG RPC_ENTRY NdrNonConformantStringMemorySize(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING format)
{
    FixedString spec = fixed_string(format);
    ULONG count;
    BYTE *payload = fixed_string_payload(msg, spec, &count);
    if (!payload) return 0;
    ULONG bytes = spec.capacity * spec.width;
    if (msg->MemorySize > UINT32_MAX - bytes) { fault(RPC_X_BAD_STUB_DATA); return 0; }
    msg->MemorySize += bytes;
    consume_string(msg, payload, count, spec.width);
    return msg->MemorySize;
}

BYTE *RPC_ENTRY NdrNonConformantStringUnmarshall(MIDL_STUB_MESSAGE *msg, BYTE **output, PFORMAT_STRING format,
                                                 BYTE must_allocate)
{
    if (!output) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    FixedString spec = fixed_string(format);
    ULONG count;
    BYTE *payload = fixed_string_payload(msg, spec, &count);
    if (!payload) return NULL;
    BYTE *out = *output;
    if (must_allocate || !out) out = NdrAllocate(msg, spec.capacity * spec.width);
    if (out) {
        RtlMoveMemory(out, payload, count * spec.width);
        *output = out;
        consume_string(msg, payload, count, spec.width);
    }
    return NULL;
}
