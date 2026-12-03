/* 使用客體 SDK 的 MIDL_STUB_MESSAGE。NDR32 的傳輸寬度與客體指標寬度各自計算。 */
#include <ndrtypes.h>

typedef struct {
    BYTE wire;
    BYTE memory;
} ScalarLayout;

static ScalarLayout scalar_layout(BYTE type)
{
    static const ScalarLayout base_types[] = {
        [FC_BYTE] = {1,1}, [FC_CHAR] = {1,1}, [FC_SMALL] = {1,1}, [FC_USMALL] = {1,1},
        [FC_WCHAR] = {2,2}, [FC_SHORT] = {2,2}, [FC_USHORT] = {2,2},
        [FC_LONG] = {4,4}, [FC_ULONG] = {4,4}, [FC_FLOAT] = {4,4},
        [FC_HYPER] = {8,8}, [FC_DOUBLE] = {8,8},
        [FC_ENUM16] = {2,4}, [FC_ENUM32] = {4,4},
        [FC_IGNORE] = {4,sizeof(void *)}, [FC_ERROR_STATUS_T] = {4,4}
    };
    if (type < sizeof(base_types)/sizeof(base_types[0])) return base_types[type];
    if (type == FC_INT3264 || type == FC_UINT3264) return (ScalarLayout){4,sizeof(void *)};
    return (ScalarLayout){0,0};
}

BYTE RPC_ENTRY NdrGetSimpleTypeBufferAlignment(BYTE type)
{
    BYTE size = scalar_layout(type).wire;
    return size ? size - 1 : 0;
}

BYTE RPC_ENTRY NdrGetSimpleTypeBufferSize(BYTE type)
{
    return scalar_layout(type).wire;
}

BYTE RPC_ENTRY NdrGetSimpleTypeMemorySize(BYTE type)
{
    return scalar_layout(type).memory;
}

/* 一次確認前導填充與整個資料，不在失敗時改動游標或目的資料。 */
static BYTE *wire_span(const MIDL_STUB_MESSAGE *msg, BYTE align, SIZE_T bytes)
{
    if (msg && msg->Buffer) {
        uintptr_t cursor = (uintptr_t)msg->Buffer;
        uintptr_t start = (uintptr_t)msg->BufferStart;
        uintptr_t end = (uintptr_t)msg->BufferEnd;
        uintptr_t padding = -cursor & (align - 1u);
        if (!start && msg->RpcMsg) start = (uintptr_t)msg->RpcMsg->Buffer;
        if (!end && start) {
            SIZE_T length = msg->BufferLength;
            if (msg->RpcMsg && msg->RpcMsg->Buffer == (void *)start && msg->RpcMsg->BufferLength)
                length = msg->RpcMsg->BufferLength;
            if (length > UINTPTR_MAX - start) goto invalid;
            end = start + length;
        }
        if (cursor >= start && padding <= UINTPTR_MAX - cursor) {
            uintptr_t aligned = cursor + padding;
            uintptr_t limit = end ? end : UINTPTR_MAX;
            if (aligned <= limit && bytes <= limit - aligned) return (BYTE *)aligned;
        }
    }
invalid:
    fault(RPC_X_BAD_STUB_DATA);
    return NULL;
}

static void clear_padding(BYTE *cursor, BYTE *payload)
{
    while (cursor != payload) *cursor++ = 0;
}

/* 固定寬度的複製能由產碼器轉成原生載入／儲存，也允許未對齊的記憶體。 */
static void copy_scalar(BYTE *dst, const BYTE *src, BYTE size)
{
    uint64_t value;
    switch (size) {
    case 1: *dst = *src; break;
    case 2: __builtin_memcpy(&value, src, 2); __builtin_memcpy(dst, &value, 2); break;
    case 4: __builtin_memcpy(&value, src, 4); __builtin_memcpy(dst, &value, 4); break;
    case 8: __builtin_memcpy(&value, src, 8); __builtin_memcpy(dst, &value, 8); break;
    }
}

static ULONG load_u32(const BYTE *p)
{
    ULONG value;
    __builtin_memcpy(&value, p, sizeof(value));
    return value;
}

static void store_u32(BYTE *p, ULONG value)
{
    __builtin_memcpy(p, &value, sizeof(value));
}

void RPC_ENTRY NdrSimpleTypeMarshall(MIDL_STUB_MESSAGE *msg, BYTE *memory, BYTE type)
{
    if (type == FC_IGNORE) return;
    ScalarLayout layout = scalar_layout(type);
    if (!layout.wire || !memory) { fault(RPC_X_BAD_STUB_DATA); return; }
    if (type == FC_ENUM16 && load_u32(memory) > INT16_MAX) {
        fault(RPC_X_ENUM_VALUE_OUT_OF_RANGE);
        return;
    }
    BYTE *payload = wire_span(msg, layout.wire, layout.wire);
    if (!payload) return;
    copy_scalar(payload, memory, layout.wire);
    clear_padding(msg->Buffer, payload);
    msg->Buffer = payload + layout.wire;
}

static void decode_scalar(BYTE type, ScalarLayout layout, BYTE *out, const BYTE *wire)
{
    BYTE extension = type == FC_INT3264 && (wire[3] & 0x80) ? 0xff : 0;
    copy_scalar(out, wire, layout.wire);
    for (unsigned i = layout.wire; i < layout.memory; ++i) out[i] = extension;
}

void RPC_ENTRY NdrSimpleTypeUnmarshall(MIDL_STUB_MESSAGE *msg, BYTE *memory, BYTE type)
{
    if (type == FC_IGNORE) return;
    ScalarLayout layout = scalar_layout(type);
    if (!layout.wire || !memory) { fault(RPC_X_BAD_STUB_DATA); return; }
    BYTE *payload = wire_span(msg, layout.wire, layout.wire);
    if (!payload) return;
    decode_scalar(type, layout, memory, payload);
    msg->Buffer = payload + layout.wire;
}

/* 配置回呼取得含表尾的完整大小。pMemoryList 指向最新的一筆，資料仍交給呼叫端。 */
typedef struct NdrAllocation {
    ULONG magic, data_size, reserved;
    struct NdrAllocation *previous;
} NdrAllocation;

void *RPC_ENTRY NdrAllocate(MIDL_STUB_MESSAGE *msg, size_t length)
{
    if (!msg || !msg->pfnAllocate || length > UINT32_MAX - 7u) {
        fault(RPC_X_BAD_STUB_DATA);
        return NULL;
    }
    SIZE_T aligned = (length + 7u) & ~(SIZE_T)7;
    if (aligned > SIZE_MAX - sizeof(NdrAllocation)) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    BYTE *data = msg->pfnAllocate(aligned + sizeof(NdrAllocation));
    if (!data) { fault(RPC_X_NO_MEMORY); return NULL; }
    NdrAllocation *entry = (NdrAllocation *)(data + aligned);
    entry->magic = UINT32_C(0x4d454d4c);
    entry->data_size = (ULONG)aligned;
    entry->reserved = 0;
    entry->previous = msg->pMemoryList;
    msg->pMemoryList = entry;
    return data;
}

/* 範圍描述元以兩個未對齊的 32 位元端點表示；比較前須轉成該 MIDL 型別。 */
static int64_t range_integer(ULONG bits, BYTE bytes, BOOL signed_type)
{
    if (bytes == 1) return signed_type ? (int8_t)bits : (uint8_t)bits;
    if (bytes == 2) return signed_type ? (int16_t)bits : (uint16_t)bits;
    return signed_type ? (int64_t)(int32_t)bits : (int64_t)bits;
}

BYTE *RPC_ENTRY NdrRangeUnmarshall(MIDL_STUB_MESSAGE *msg, BYTE **memory, PFORMAT_STRING format,
                                   BYTE must_allocate)
{
    if (!format || format[0] != FC_RANGE) { fault(RPC_S_INTERNAL_ERROR); return NULL; }
    BYTE type = format[1] & 0xf;
    ScalarLayout layout = scalar_layout(type);
    if (!layout.wire || layout.wire > sizeof(ULONG) || type == FC_FLOAT || type == FC_IGNORE) {
        fault(RPC_S_INTERNAL_ERROR);
        return NULL;
    }
    if (!memory) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    BYTE *payload = wire_span(msg, layout.wire, layout.wire);
    if (!payload) return NULL;
    uint64_t bits = 0;
    copy_scalar((BYTE *)&bits, payload, layout.wire);
    BOOL signed_type = type == FC_CHAR || type == FC_SMALL || type == FC_SHORT ||
                       type == FC_LONG || type == FC_ENUM32;
    int64_t value = range_integer(bits, layout.wire, signed_type);
    int64_t low = range_integer(load_u32(format + 2), layout.memory, signed_type);
    int64_t high = range_integer(load_u32(format + 6), layout.memory, signed_type);
    if (value < low || value > high) { fault(RPC_S_INVALID_BOUND); return NULL; }
    BYTE *out = *memory;
    if (must_allocate || !out) out = NdrAllocate(msg, layout.memory);
    if (out) {
        decode_scalar(type, layout, out, payload);
        *memory = out;
        msg->Buffer = payload + layout.wire;
    }
    return NULL;
}
