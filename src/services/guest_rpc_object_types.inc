/* RPC 物件 UUID 對應是程序狀態。登錄的型別優先，查詢回呼可重入登錄函式。 */
typedef struct RpcObjectType {
    UUID object, type;
    struct RpcObjectType *next;
} RpcObjectType;

static SRWLOCK object_type_lock = SRWLOCK_INIT;
static RpcObjectType *object_types[64];
static RPC_OBJECT_INQ_FN *object_inquiry;

static BOOL same_uuid(const UUID *left, const UUID *right)
{
    const BYTE *a = (const BYTE *)left, *b = (const BYTE *)right;
    for (unsigned i = 0; i < sizeof(UUID); ++i)
        if (a[i] != b[i]) return FALSE;
    return TRUE;
}

static BOOL nil_uuid(const UUID *value)
{
    static const UUID nil = {0};
    return !value || same_uuid(value, &nil);
}

static RpcObjectType **find_object_type(const UUID *object)
{
    const BYTE *bytes = (const BYTE *)object;
    ULONG hash = 2166136261u;
    for (unsigned i = 0; i < sizeof(UUID); ++i) hash = (hash ^ bytes[i]) * 16777619u;
    RpcObjectType **slot = &object_types[hash % (sizeof(object_types)/sizeof(object_types[0]))];
    while (*slot && !same_uuid(&(*slot)->object, object)) slot = &(*slot)->next;
    return slot;
}

RPC_STATUS RPC_ENTRY RpcObjectSetType(UUID *object, UUID *type)
{
    if (nil_uuid(object)) return RPC_S_INVALID_OBJECT;
    AcquireSRWLockExclusive(&object_type_lock);
    RpcObjectType **slot = find_object_type(object);
    RpcObjectType *current = *slot;
    RPC_STATUS status = RPC_S_OK;
    if (nil_uuid(type)) {
        if (current) {
            *slot = current->next;
            HeapFree(GetProcessHeap(), 0, current);
        }
    } else if (current) {
        status = RPC_S_ALREADY_REGISTERED;
    } else {
        RpcObjectType *entry = HeapAlloc(GetProcessHeap(), 0, sizeof(*entry));
        if (entry) {
            entry->object = *object;
            entry->type = *type;
            entry->next = NULL;
            *slot = entry;
        } else status = RPC_S_OUT_OF_MEMORY;
    }
    ReleaseSRWLockExclusive(&object_type_lock);
    return status;
}

RPC_STATUS RPC_ENTRY RpcObjectSetInqFn(RPC_OBJECT_INQ_FN *inquiry)
{
    AcquireSRWLockExclusive(&object_type_lock);
    object_inquiry = inquiry;
    ReleaseSRWLockExclusive(&object_type_lock);
    return RPC_S_OK;
}

RPC_STATUS RPC_ENTRY RpcObjectInqType(UUID *object, UUID *type)
{
    UUID answer = {0};
    RPC_STATUS status = RPC_S_OK;
    if (!nil_uuid(object)) {
        AcquireSRWLockShared(&object_type_lock);
        RpcObjectType *entry = *find_object_type(object);
        RPC_OBJECT_INQ_FN *inquiry = object_inquiry;
        BOOL registered = entry != NULL;
        if (registered) answer = entry->type;
        ReleaseSRWLockShared(&object_type_lock);
        if (!registered) {
            status = RPC_S_OBJECT_NOT_FOUND;
            if (inquiry) inquiry(object, &answer, &status);
        }
    }
    if (type) *type = answer;
    return status;
}
