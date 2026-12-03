/* MES 控制代碼、回呼與配置的位址全部屬於客體。由三種傳輸方式共用序列化游標。 */
#include <midles.h>
#include <stddef.h>

enum { mes_v1_header = 8, mes_v2_header = 64, mes_v2_private = 16,
       mes_v2_scalar = mes_v2_private + 16 };

typedef struct {
    MIDL_ES_HANDLE_STYLE style;
    MIDL_ES_CODE operation;
    BYTE *fixed;
    ULONG capacity;
    char **dynamic;
    ULONG *encoded;
    void *user;
    MIDL_ES_ALLOC allocate;
    MIDL_ES_WRITE write;
    MIDL_ES_READ read;
} MesMode;

typedef struct {
    uintptr_t guard;
    MesMode mode;
    ULONG position;
    BYTE version, big_endian;
    BYTE *published;
    void (RPC_ENTRY *release)(void *);
    const BYTE *fragment;
    unsigned available, buffered;
    BYTE prefix[mes_v2_header + mes_v2_scalar];
} MesStream;

static uintptr_t mes_guard(const MesStream *s)
{
    return (uintptr_t)s ^ 0x4d455331u;
}

static BOOL mes_owned(MesStream *s)
{
    if (!s) return FALSE;
    SIZE_T bytes = HeapSize(GetProcessHeap(), 0, s);
    return bytes != (SIZE_T)-1 && bytes >= sizeof(*s) && s->guard == mes_guard(s);
}

static RPC_STATUS mes_apply(MesStream *s, handle_t *out, const MesMode *mode)
{
    if (s) {
        if (!mes_owned(s)) return RPC_S_INVALID_ARG;
    } else {
        if (!out) return RPC_S_INVALID_ARG;
        s = HeapAlloc(GetProcessHeap(), 0, sizeof(*s));
        if (!s) return RPC_S_OUT_OF_MEMORY;
    }
    s->guard = mes_guard(s);
    s->mode = *mode;
    s->position = 0;
    s->version = s->big_endian = 0;
    /* 已交回的動態緩衝區仍由呼叫端持有；重設後的首次編碼另行配置。 */
    s->published = NULL;
    s->release = NULL;
    s->fragment = NULL;
    s->available = s->buffered = 0;
    if (out) *out = s;
    return RPC_S_OK;
}

static RPC_STATUS mes_buffer_mode(MesStream *s, handle_t *out, ULONG style, MIDL_ES_CODE op,
                                  char **buffer, ULONG size, ULONG *encoded)
{
    if (!buffer || (style != MES_FIXED_BUFFER_HANDLE && style != MES_DYNAMIC_BUFFER_HANDLE) ||
        (op != MES_ENCODE && op != MES_ENCODE_NDR64 && op != MES_DECODE)) return RPC_S_INVALID_ARG;
    MesMode mode = {.style = (MIDL_ES_HANDLE_STYLE)style, .operation = op, .encoded = encoded};
    if (style == MES_FIXED_BUFFER_HANDLE || op == MES_DECODE) {
        unsigned alignment = op == MES_ENCODE_NDR64 ? 16 : 8;
        mode.fixed = (BYTE *)*buffer;
        mode.capacity = size;
        if (!mode.fixed) return RPC_S_INVALID_ARG;
        if ((uintptr_t)mode.fixed & (alignment-1)) return RPC_X_INVALID_BUFFER;
        if (!size || (size & 7) || size > UINTPTR_MAX - (uintptr_t)mode.fixed) return RPC_S_INVALID_ARG;
    } else mode.dynamic = buffer;
    if (op != MES_DECODE && !encoded) return RPC_S_INVALID_ARG;
    return mes_apply(s, out, &mode);
}

RPC_STATUS RPC_ENTRY MesEncodeFixedBufferHandleCreate(char *buffer, ULONG size, ULONG *encoded, handle_t *out)
{
    return mes_buffer_mode(NULL, out, MES_FIXED_BUFFER_HANDLE, MES_ENCODE, &buffer, size, encoded);
}

RPC_STATUS RPC_ENTRY MesEncodeDynBufferHandleCreate(char **buffer, ULONG *encoded, handle_t *out)
{
    return mes_buffer_mode(NULL, out, MES_DYNAMIC_BUFFER_HANDLE, MES_ENCODE, buffer, 0, encoded);
}

RPC_STATUS RPC_ENTRY MesDecodeBufferHandleCreate(char *buffer, ULONG size, handle_t *out)
{
    return mes_buffer_mode(NULL, out, MES_FIXED_BUFFER_HANDLE, MES_DECODE, &buffer, size, NULL);
}

RPC_STATUS RPC_ENTRY MesBufferHandleReset(handle_t handle, ULONG style, MIDL_ES_CODE op,
                                          char **buffer, ULONG size, ULONG *encoded)
{
    return mes_buffer_mode(handle, NULL, style, op, buffer, size, encoded);
}

static RPC_STATUS mes_incremental_mode(MesStream *s, handle_t *out, void *user, MIDL_ES_ALLOC allocate,
                                       MIDL_ES_WRITE write, MIDL_ES_READ read, MIDL_ES_CODE op)
{
    if (op == MES_DECODE) {
        if (!read) return RPC_S_INVALID_ARG;
    } else if ((op != MES_ENCODE && op != MES_ENCODE_NDR64) || !allocate || !write)
        return RPC_S_INVALID_ARG;
    MesMode mode = {.style = MES_INCREMENTAL_HANDLE, .operation = op, .user = user,
                    .allocate = allocate, .write = write, .read = read};
    return mes_apply(s, out, &mode);
}

RPC_STATUS RPC_ENTRY MesEncodeIncrementalHandleCreate(void *user, MIDL_ES_ALLOC allocate, MIDL_ES_WRITE write,
                                                     handle_t *out)
{
    return mes_incremental_mode(NULL, out, user, allocate, write, NULL, MES_ENCODE);
}

RPC_STATUS RPC_ENTRY MesDecodeIncrementalHandleCreate(void *user, MIDL_ES_READ read, handle_t *out)
{
    return mes_incremental_mode(NULL, out, user, NULL, NULL, read, MES_DECODE);
}

RPC_STATUS RPC_ENTRY MesIncrementalHandleReset(handle_t handle, void *user, MIDL_ES_ALLOC allocate,
                                              MIDL_ES_WRITE write, MIDL_ES_READ read, MIDL_ES_CODE op)
{
    return mes_incremental_mode(handle, NULL, user, allocate, write, read, op);
}

RPC_STATUS RPC_ENTRY MesHandleFree(handle_t handle)
{
    MesStream *s = handle;
    if (!mes_owned(s)) return RPC_S_INVALID_ARG;
    s->guard = 0;
    return HeapFree(GetProcessHeap(), 0, s) ? RPC_S_OK : RPC_S_INVALID_ARG;
}

/* 動態模式保留前一區塊的釋放函式；不同 stub 接續寫入也用各自的配置器。 */
static RPC_STATUS mes_append(MesStream *s, const MIDL_STUB_DESC *desc, const BYTE *data, unsigned size)
{
    if (size > UINT32_MAX - s->position) return RPC_S_INVALID_BOUND;
    ULONG end = s->position + size;
    unsigned mask = s->mode.operation == MES_ENCODE_NDR64 ? 15 : 7;
    if (s->mode.style == MES_INCREMENTAL_HANDLE) {
        char *block = NULL;
        unsigned room = size;
        s->mode.allocate(s->mode.user, &block, &room);
        if (!block || room < size) return RPC_S_OUT_OF_MEMORY;
        if ((uintptr_t)block & mask) return RPC_X_INVALID_BUFFER;
        RtlMoveMemory(block, data, size);
        s->mode.write(s->mode.user, block, size);
    } else if (s->mode.style == MES_FIXED_BUFFER_HANDLE) {
        if (end > s->mode.capacity) return RPC_X_INVALID_BUFFER;
        RtlMoveMemory(s->mode.fixed + s->position, data, size);
    } else {
        if (!desc || !desc->pfnAllocate || !desc->pfnFree) return RPC_S_INVALID_ARG;
        BYTE *block = desc->pfnAllocate(end);
        if (!block) return RPC_S_OUT_OF_MEMORY;
        if ((uintptr_t)block & mask) { desc->pfnFree(block); return RPC_X_INVALID_BUFFER; }
        BYTE *previous = s->published;
        void (RPC_ENTRY *free_previous)(void *) = s->release;
        if (previous) RtlMoveMemory(block, previous, s->position);
        RtlMoveMemory(block + s->position, data, size);
        *s->mode.dynamic = (char *)block;
        s->published = block;
        s->release = desc->pfnFree;
        if (previous) free_previous(previous);
    }
    s->position = end;
    if (s->mode.encoded) *s->mode.encoded = end;
    return RPC_S_OK;
}

/* 先檢查整筆標量再推進游標。Read 回呼可重用同一塊空間，未用完的片段留到下一筆。 */
static RPC_STATUS mes_peek(MesStream *s, unsigned size, const BYTE **out)
{
    if (size > UINT32_MAX - s->position) return RPC_S_INVALID_BOUND;
    if (s->mode.style != MES_INCREMENTAL_HANDLE) {
        if (size > s->mode.capacity - s->position) return RPC_X_INVALID_BUFFER;
        *out = s->mode.fixed + s->position;
        return RPC_S_OK;
    }
    if (size > sizeof(s->prefix)) return RPC_S_INVALID_BOUND;
    while (s->buffered < size) {
        unsigned take = size - s->buffered;
        if (!s->available) {
            char *fragment = NULL;
            unsigned supplied = take;
            s->mode.read(s->mode.user, &fragment, &supplied);
            if (!fragment || !supplied || ((uintptr_t)fragment & 7) ||
                supplied > UINTPTR_MAX - (uintptr_t)fragment) return RPC_X_INVALID_BUFFER;
            s->fragment = (BYTE *)fragment;
            s->available = supplied;
        }
        if (take > s->available) take = s->available;
        RtlMoveMemory(s->prefix + s->buffered, s->fragment, take);
        s->buffered += take;
        s->fragment += take;
        s->available -= take;
    }
    *out = s->prefix;
    return RPC_S_OK;
}

static const BYTE mes_ndr32[20] = {4,0x5d,0x88,0x8a,0xeb,0x1c,0xc9,0x11,0x9f,0xe8,8,0,0x2b,0x10,0x48,0x60,2};
static const BYTE mes_ndr64[20] = {0x33,5,0x71,0x71,0xba,0xbe,0x37,0x49,0x83,0x19,0xb5,0xdb,0xef,0x9c,0xcc,0x36,1};

static BOOL mes_syntax(const BYTE *wire, const BYTE syntax[20])
{
    for (unsigned i = 0; i < 20; ++i) if (wire[i] != syntax[i]) return FALSE;
    return TRUE;
}

static BOOL mes_width(short size)
{
    return size == 1 || size == 2 || size == 4 || size == 8;
}

static unsigned mes_common_size(unsigned version)
{
    return version == 2 ? mes_v2_header : mes_v1_header;
}

static unsigned mes_scalar_span(unsigned version)
{
    return version == 2 ? mes_v2_scalar : 8;
}

size_t RPC_ENTRY NdrMesSimpleTypeAlignSize(handle_t handle)
{
    MesStream *s = handle;
    if (!s || s->guard != mes_guard(s)) { fault(RPC_S_INVALID_ARG); return 0; }
    unsigned version = s->mode.operation == MES_ENCODE_NDR64 ? 2 : 1;
    if (s->mode.operation == MES_DECODE) {
        if (s->version) version = s->version;
        else {
            const BYTE *wire;
            RPC_STATUS status = mes_peek(s, mes_v1_header, &wire);
            if (status) { fault(status); return 0; }
            version = wire[0];
            if (version != 1 && version != 2) { fault(RPC_X_WRONG_ES_VERSION); return 0; }
        }
    }
    return (s->version ? 0 : mes_common_size(version)) + mes_scalar_span(version);
}

void RPC_ENTRY NdrMesSimpleTypeEncode(handle_t handle, const MIDL_STUB_DESC *desc, const void *object, short size)
{
    MesStream *s = handle;
    if (!s || s->guard != mes_guard(s) || !object || !mes_width(size)) { fault(RPC_S_INVALID_ARG); return; }
    if (s->mode.operation == MES_DECODE) { fault(RPC_X_INVALID_ES_ACTION); return; }
    unsigned version = s->mode.operation == MES_ENCODE_NDR64 ? 2 : 1;
    unsigned header = s->version ? 0 : mes_common_size(version);
    unsigned total = header + mes_scalar_span(version);
    BYTE wire[mes_v2_header + mes_v2_scalar] = {0};
    if (header) {
        wire[0] = (BYTE)version;
        wire[1] = 0x10;
        wire[2] = (BYTE)header;
        for (unsigned i = 4; i < (version == 2 ? 24u : 8u); ++i) wire[i] = 0xcc;
        if (version == 2) {
            const RPC_CLIENT_INTERFACE *iface = desc ? desc->RpcInterfaceInformation : NULL;
            if (!iface || iface->Length < offsetof(RPC_CLIENT_INTERFACE, TransferSyntax)) {
                fault(RPC_S_UNKNOWN_IF);
                return;
            }
            RtlMoveMemory(wire + 24, mes_ndr64, 20);
            RtlMoveMemory(wire + 44, &iface->InterfaceId, sizeof(iface->InterfaceId));
        }
    }
    unsigned payload = header;
    if (version == 2) {
        store_u32(wire + header, 16);
        payload += mes_v2_private;
    }
    copy_scalar(wire + payload, object, (BYTE)size);
    RPC_STATUS status = mes_append(s, desc, wire, total);
    if (status) { fault(status); return; }
    s->version = (BYTE)version;
}

void RPC_ENTRY NdrMesSimpleTypeDecode(handle_t handle, void *object, short size)
{
    MesStream *s = handle;
    if (!s || s->guard != mes_guard(s) || !object || !mes_width(size)) { fault(RPC_S_INVALID_ARG); return; }
    if (s->mode.operation != MES_DECODE) { fault(RPC_X_INVALID_ES_ACTION); return; }
    unsigned version = s->version, header = 0;
    BOOL big = s->big_endian;
    const BYTE *wire;
    RPC_STATUS status;
    if (!version) {
        status = mes_peek(s, mes_v1_header, &wire);
        if (status) { fault(status); return; }
        version = wire[0];
        if (version != 1 && version != 2) { fault(RPC_X_WRONG_ES_VERSION); return; }
        header = mes_common_size(version);
        big = wire[1] == 0;
        if ((wire[1] != 0x10 && !(version == 1 && big)) || wire[2] != header || wire[3]) {
            fault(RPC_X_BAD_STUB_DATA); return;
        }
    }
    unsigned total = header + mes_scalar_span(version);
    status = mes_peek(s, total, &wire);
    if (status) { fault(status); return; }
    unsigned payload = header;
    if (version == 2) {
        if (header && !mes_syntax(wire+24, mes_ndr64) && !mes_syntax(wire+24, mes_ndr32)) {
            fault(RPC_S_UNSUPPORTED_TRANS_SYN); return;
        }
        if (load_u32(wire + header) != 16) { fault(RPC_X_BAD_STUB_DATA); return; }
        payload += mes_v2_private;
    }
    BYTE value[8];
    copy_scalar(value, wire + payload, (BYTE)size);
    if (big) {
        for (short i = 0; i < size; ++i) ((BYTE *)object)[i] = value[size-1-i];
    } else copy_scalar(object, value, (BYTE)size);
    s->position += total;
    s->version = (BYTE)version;
    s->big_endian = (BYTE)big;
    s->buffered = 0;
}
