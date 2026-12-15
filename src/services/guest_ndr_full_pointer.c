/* 完整指標在同一次 RPC 呼叫內共用識別碼，兩個方向的走訪旗標分別保存。
 * 對外保留 rpcndr.h 的表與鏈結布局。僅表本身擁有內部紀錄，不擁有 pointee。 */
#define _RPCRT4_
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <rpc.h>
#include <rpcndr.h>
#include <stdint.h>

typedef FULL_PTR_TO_REFID_ELEMENT Node;
typedef struct {
    FULL_PTR_XLAT_TABLES api;
    SRWLOCK lock;
} PointerTable;

static void fault(DWORD status)
{
    RaiseException(status, EXCEPTION_NONCONTINUABLE, 0, NULL);
}

#include "guest_ndr_values.inc"
#include "guest_ndr_fixed_strings.inc"
#include "guest_ndr_conformant_strings.inc"
#include "guest_rpc_mes.inc"
#include "guest_rpc_object_types.inc"
#include "guest_rpc_stub_memory.inc"
#include "guest_ndr_stub_init.inc"
#include "guest_ndr_types.inc"
#include "guest_ndr_runtime.inc"
#include "guest_ndr_interp.inc"
#include "guest_ndr_async.inc"
#include "guest_ndr_proxy.inc"
#include "guest_ndr_pickle.inc"

/* 指標欄與狀態欄同時換代，配置失敗時保留兩者原來的位置及內容。 */
static BOOL reserve_ids(FULL_PTR_XLAT_TABLES *t, ULONG count)
{
    ULONG old = t->RefIdToPointer.NumberOfEntries;
    if (count <= old) return TRUE;
    ULONG capacity = count;
    if (old <= UINT32_MAX / 2 && old * 2 > capacity) capacity = old * 2;
    if ((uint64_t)capacity * (sizeof(void *)+1) > SIZE_MAX) return FALSE;
    HANDLE heap = GetProcessHeap();
    void **slots = HeapAlloc(heap, HEAP_ZERO_MEMORY, (SIZE_T)capacity * (sizeof(void *)+1));
    if (!slots) return FALSE;
    BYTE *state = (BYTE *)(slots+capacity);
    for (ULONG i=0; i<old; ++i) {
        slots[i] = t->RefIdToPointer.XlatTable[i];
        state[i] = t->RefIdToPointer.StateTable[i];
    }
    if (old) HeapFree(heap, 0, t->RefIdToPointer.XlatTable);
    t->RefIdToPointer.XlatTable = slots;
    t->RefIdToPointer.StateTable = state;
    t->RefIdToPointer.NumberOfEntries = capacity;
    return TRUE;
}

static Node **bucket(FULL_PTR_XLAT_TABLES *t, const void *pointer)
{
    uintptr_t value = (uintptr_t)pointer;
    value ^= value >> 11;
    value ^= value >> 4;
    return &t->PointerToRefId.XlatTable[value & t->PointerToRefId.HashMask];
}

static Node *lookup(Node *node, const void *pointer)
{
    while (node && node->Pointer != pointer) node = node->Next;
    return node;
}

static BOOL add_binding(FULL_PTR_XLAT_TABLES *t, void *pointer, ULONG id, BYTE state)
{
    Node *node = HeapAlloc(GetProcessHeap(), 0, sizeof(*node));
    if (!node) return FALSE;
    if (id == UINT32_MAX || !reserve_ids(t, id+1)) {
        HeapFree(GetProcessHeap(), 0, node);
        return FALSE;
    }
    Node **head = bucket(t, pointer);
    *node = (Node){.Next=*head, .Pointer=pointer, .RefId=id, .State=state};
    *head = node;
    t->RefIdToPointer.XlatTable[id] = pointer;
    if (t->NextRefId <= id) t->NextRefId = id+1;
    return TRUE;
}

PFULL_PTR_XLAT_TABLES RPC_ENTRY NdrFullPointerXlatInit(ULONG hint, XLAT_SIDE side)
{
    HANDLE heap = GetProcessHeap();
    ULONG count = hint ? hint : 512;
    /* 雜湊槽大小只取自初始化提示，識別碼表則依收到的實際 ID 成長。 */
    ULONG buckets = 16;
    while (buckets < count && buckets < UINT32_MAX/2) buckets *= 2;
    PointerTable *table = HeapAlloc(heap, HEAP_ZERO_MEMORY, sizeof(*table));
    SIZE_T bucket_bytes;
    if (table && !__builtin_mul_overflow((SIZE_T)buckets, sizeof(Node *), &bucket_bytes)) {
        FULL_PTR_XLAT_TABLES *t = &table->api;
        t->PointerToRefId.XlatTable = HeapAlloc(heap, HEAP_ZERO_MEMORY, bucket_bytes);
        if (t->PointerToRefId.XlatTable && reserve_ids(t,count)) {
            t->PointerToRefId.HashMask = buckets-1;
            t->PointerToRefId.NumberOfBuckets = buckets;
            t->NextRefId = 1;
            t->XlatSide = side;
            InitializeSRWLock(&table->lock);
            return t;
        }
        if (t->PointerToRefId.XlatTable) HeapFree(heap,0,t->PointerToRefId.XlatTable);
    }
    if (table) HeapFree(heap,0,table);
    fault(RPC_S_OUT_OF_MEMORY);
    return NULL;
}

void RPC_ENTRY NdrFullPointerXlatFree(FULL_PTR_XLAT_TABLES *t)
{
    if (!t) return;
    HANDLE heap = GetProcessHeap();
    for (ULONG i=0; i<t->PointerToRefId.NumberOfBuckets; ++i) {
        Node *node = t->PointerToRefId.XlatTable[i];
        while (node) {
            Node *next = node->Next;
            HeapFree(heap,0,node);
            node = next;
        }
    }
    HeapFree(heap,0,t->PointerToRefId.XlatTable);
    HeapFree(heap,0,t->RefIdToPointer.XlatTable);
    HeapFree(heap,0,t);
}

int RPC_ENTRY NdrFullPointerQueryPointer(FULL_PTR_XLAT_TABLES *t, void *pointer, BYTE phase, ULONG *id)
{
    if (!pointer) { *id=0; return 1; }
    PointerTable *table = (PointerTable *)t;
    AcquireSRWLockExclusive(&table->lock);
    Node *node = lookup(*bucket(t,pointer),pointer);
    BOOL ok = TRUE;
    int visited = 0;
    if (node) {
        *id = node->RefId;
        visited = (node->State & phase) != 0;
        if (!visited) node->State |= phase;
    } else {
        ULONG next = t->NextRefId;
        ok = add_binding(t,pointer,next,phase);
        if (ok) {
            t->RefIdToPointer.StateTable[next] = phase;
            *id = next;
        }
    }
    ReleaseSRWLockExclusive(&table->lock);
    if (!ok) fault(RPC_S_OUT_OF_MEMORY);
    return visited;
}

int RPC_ENTRY NdrFullPointerQueryRefId(FULL_PTR_XLAT_TABLES *t, ULONG id, BYTE phase, void **pointer)
{
    if (!id) return 1;
    PointerTable *table = (PointerTable *)t;
    AcquireSRWLockExclusive(&table->lock);
    BOOL ok = id != UINT32_MAX && reserve_ids(t,id+1);
    int visited = 0;
    if (ok) {
        if (t->NextRefId <= id) t->NextRefId = id+1;
        *pointer = t->RefIdToPointer.XlatTable[id];
        BYTE *state = &t->RefIdToPointer.StateTable[id];
        visited = (*state & phase) != 0;
        if (!visited) *state |= phase;
    }
    ReleaseSRWLockExclusive(&table->lock);
    if (!ok) fault(RPC_S_OUT_OF_MEMORY);
    return visited;
}

void RPC_ENTRY NdrFullPointerInsertRefId(FULL_PTR_XLAT_TABLES *t, ULONG id, void *pointer)
{
    if (!id) return;
    PointerTable *table = (PointerTable *)t;
    AcquireSRWLockExclusive(&table->lock);
    BOOL ok = add_binding(t,pointer,id,0);
    ReleaseSRWLockExclusive(&table->lock);
    if (!ok) fault(RPC_S_OUT_OF_MEMORY);
}

int RPC_ENTRY NdrFullPointerFree(FULL_PTR_XLAT_TABLES *t, void *pointer)
{
    if (!pointer) return 1;
    PointerTable *table = (PointerTable *)t;
    AcquireSRWLockExclusive(&table->lock);
    Node *node = lookup(*bucket(t,pointer),pointer);
    const BYTE freed = 0x20;
    int first = node && !(node->State & freed);
    if (first) {
        node->State |= freed;
        t->RefIdToPointer.StateTable[node->RefId] |= freed;
    }
    ReleaseSRWLockExclusive(&table->lock);
    return first;
}
