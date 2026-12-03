/* 每次呼叫的 correlation cache 由 stub message 持有；內嵌空間不足時改用客體 heap。
 * 先保留紀錄，目的地完成配置才排進驗證佇列。配置器或 expression 回呼可進入另一個 stub。 */
typedef struct CorrelationEntry CorrelationEntry;
typedef struct _NDR_CORRELATION_INFO CorrelationCache;

struct CorrelationEntry {
    CorrelationEntry *next, *next_allocated;
    CorrelationCache *cache;
    const BYTE *destination;
    BYTE *stack, *memory;
    const MIDL_STUB_DESC *stub;
    ULONG_PTR max_count;
    ULONG wire_count;
    BYTE expression[4];
};

struct _NDR_CORRELATION_INFO {
    CorrelationEntry *head, *tail, *available, *allocated;
    MIDL_STUB_MESSAGE *owner, *active;
    SIZE_T used, capacity;
    BOOL heap_owned;
    CorrelationEntry inline_entries[];
};

void RPC_ENTRY NdrCorrelationInitialize(MIDL_STUB_MESSAGE *msg, void *storage, ULONG bytes, ULONG flags)
{
    /* flags 為保留參數。CacheSize 以 bytes 計；不假設呼叫者提供的 BYTE 陣列已對齊。 */
    (void)flags;
    if (!msg) { fault(RPC_X_BAD_STUB_DATA); return; }
    const SIZE_T padding = (0u-(uintptr_t)storage) & (_Alignof(CorrelationCache)-1u);
    CorrelationCache *cache;
    if (storage && bytes >= padding && bytes-padding >= sizeof(*cache)) {
        cache = (CorrelationCache *)((BYTE *)storage + padding);
        *cache = (CorrelationCache){0};
        cache->capacity = (bytes-padding-sizeof(*cache))/sizeof(CorrelationEntry);
    } else {
        cache = HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*cache));
        if (!cache) { fault(RPC_S_OUT_OF_MEMORY); return; }
        cache->heap_owned = TRUE;
    }
    cache->owner = msg;
    if (!msg->CorrDespIncrement) msg->CorrDespIncrement = 2;
    msg->fHasNewCorrDesc = 1;
    msg->pCorrInfo = cache;
}

static CorrelationEntry *prepare_string_correlation(MIDL_STUB_MESSAGE *msg, PFORMAT_STRING corr, ULONG capacity)
{
    CorrelationCache *cache = msg->pCorrInfo;
    if (!cache) { fault(RPC_X_BAD_STUB_DATA); return NULL; }
    unsigned kind = corr[0]&0xf0;
    if (((kind == FC_TOP_LEVEL_CONFORMANCE || kind == FC_TOP_LEVEL_MULTID_CONFORMANCE) && !msg->StackTop) ||
        (kind == FC_POINTER_CONFORMANCE && !msg->Memory)) {
        /* 延後比對需要真正的參數來源；unmarshal 本身會以封包值覆寫 MaxCount。 */
        fault(RPC_X_BAD_STUB_DATA); return NULL;
    }
    CorrelationEntry *entry = cache->available;
    if (entry) cache->available = entry->next;
    else if (cache->used < cache->capacity) entry = &cache->inline_entries[cache->used++];
    else {
        entry = HeapAlloc(GetProcessHeap(),0,sizeof(*entry));
        if (!entry) { fault(RPC_S_OUT_OF_MEMORY); return NULL; }
        entry->next_allocated = cache->allocated;
        cache->allocated = entry;
    }
    entry->cache = cache;
    __builtin_memcpy(entry->expression,corr,sizeof(entry->expression));
    entry->stack = msg->StackTop;
    entry->memory = msg->Memory;
    entry->stub = msg->StubDesc;
    entry->max_count = msg->MaxCount;
    entry->wire_count = capacity;
    return entry;
}

static void commit_string_correlation(CorrelationEntry *entry, const BYTE *destination)
{
    CorrelationCache *cache = entry->cache;
    entry->destination = destination;
    entry->next = NULL;
    if (cache->tail) cache->tail->next = entry;
    else cache->head = entry;
    cache->tail = entry;
}

void RPC_ENTRY NdrCorrelationPass(MIDL_STUB_MESSAGE *msg)
{
    if (!msg) { fault(RPC_X_BAD_STUB_DATA); return; }
    CorrelationCache *cache = msg->pCorrInfo;
    if (!cache) return;
    MIDL_STUB_MESSAGE *owner = cache->owner;
    while (cache->head) {
        CorrelationEntry *entry = cache->head;
        cache->head = entry->next;
        if (!cache->head) cache->tail = NULL;
        /* 同一個 expression 若再次呼叫 Pass，它可處理其後的項目；目前的元素由外層負責。
         * 取出本地副本後才執行回呼，即使回呼清理了整次呼叫也不會再讀舊紀錄。 */
        BYTE expression[4];
        __builtin_memcpy(expression,entry->expression,sizeof(expression));
        const BYTE *destination = entry->destination;
        ULONG expected = entry->wire_count;
        MIDL_STUB_MESSAGE evaluate = *msg;
        evaluate.StackTop = entry->stack;
        evaluate.Memory = entry->memory;
        evaluate.MaxCount = entry->max_count;
        evaluate.StubDesc = entry->stub;
        MIDL_STUB_MESSAGE *outer = cache->active;
        cache->active = &evaluate;
        ULONG count = string_capacity(&evaluate,expression,destination);
        if (owner->pCorrInfo != cache || cache->active != &evaluate) {
            fault(RPC_X_BAD_STUB_DATA); return;
        }
        cache->active = outer;
        if (count != expected) {
            entry->next = cache->head;
            cache->head = entry;
            if (!cache->tail) cache->tail = entry;
            fault(RPC_S_INVALID_BOUND); return;
        }
        entry->next = cache->available;
        cache->available = entry;
    }
}

void RPC_ENTRY NdrCorrelationFree(MIDL_STUB_MESSAGE *msg)
{
    if (!msg) return;
    CorrelationCache *cache = msg->pCorrInfo;
    if (!cache) return;
    msg->pCorrInfo = NULL;
    if (cache->owner->pCorrInfo == cache) cache->owner->pCorrInfo = NULL;
    HANDLE heap = GetProcessHeap();
    CorrelationEntry *entry = cache->allocated;
    while (entry) {
        CorrelationEntry *next = entry->next_allocated;
        HeapFree(heap,0,entry);
        entry = next;
    }
    if (cache->heap_owned) HeapFree(heap,0,cache);
}
