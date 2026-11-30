/* NDIS 緩衝區描述元共用核心的 MDL。另存池歸屬，避免把私有欄位寫入公開的 MDL 或 PFN 陣列。 */
typedef struct BufferPool BufferPool;
typedef struct BufferSlot {
    struct BufferSlot *next;
    BufferPool *owner;
    PMDL mdl;
} BufferSlot;

struct BufferPool {
    UINT capacity,used;
    BOOLEAN closing;
};

static const ULONG buffer_tag=0x426b644e;
/* 載入器只將此狀態所在的 PE 資料段設為可寫；其他段沿用常駐映像保護。 */
__declspec(dllexport) struct {
    void *lock;
    BufferSlot *owners[64];
    UINT active;
} ndis_buffer_state;

static BufferSlot **buffer_bucket(PMDL mdl) {
    return &ndis_buffer_state.owners[((uintptr_t)mdl>>4)%64];
}

void API NdisAllocateBufferPool(NTSTATUS *status,void **handle,UINT count) {
    *status=STATUS_INSUFFICIENT_RESOURCES;
    *handle=NULL;
    BufferPool *pool=ExAllocatePoolWithTag(NonPagedPool,sizeof(*pool),buffer_tag);
    if (!pool) return;
    pool->closing=FALSE;
    pool->used=0;
    pool->capacity=count;
    *handle=pool;
    *status=STATUS_SUCCESS;
}

void API NdisFreeBufferPool(BufferPool *pool) {
    AcquireSRWLockExclusive(&ndis_buffer_state.lock);
    pool->closing=TRUE;
    BOOLEAN release=pool->used==0;
    ReleaseSRWLockExclusive(&ndis_buffer_state.lock);
    if (release) ExFreePoolWithTag(pool,buffer_tag);
}

static PMDL allocate_buffer_mdl(BufferPool *pool,void *address,UINT length) {
    if (!length || length>UINT32_MAX-4095 || (uintptr_t)address>UINTPTR_MAX-(length-1)) return NULL;
    if (!pool) return guest_IoAllocateMdl(address,length,FALSE,FALSE,NULL);
    SIZE_T size=guest_MmSizeOfMdl(address,length);
    PMDL mdl=ExAllocatePoolWithTag(NonPagedPool,size+sizeof(BufferSlot),mdl_pool_tag);
    if (!mdl) return NULL;
    guest_MmCreateMdl(mdl,address,length);
    /* PFN 陣列後方依指標對齊。公開的 mdl 仍為配置起點，釋放不依賴可變動的 ByteCount。 */
    BufferSlot *slot=(BufferSlot *)((UCHAR *)mdl+size);
    AcquireSRWLockExclusive(&ndis_buffer_state.lock);
    BOOLEAN attached=!pool->closing && pool->used<pool->capacity;
    if (attached) {
        ++pool->used;
        slot->owner=pool;
        slot->mdl=mdl;
        BufferSlot **bucket=buffer_bucket(mdl);
        slot->next=*bucket;
        *bucket=slot;
        __atomic_add_fetch(&ndis_buffer_state.active,1,__ATOMIC_RELEASE);
    }
    ReleaseSRWLockExclusive(&ndis_buffer_state.lock);
    if (attached) return mdl;
    ExFreePoolWithTag(mdl,mdl_pool_tag);
    return NULL;
}

static void detach_buffer(PMDL mdl) {
    if (!__atomic_load_n(&ndis_buffer_state.active,__ATOMIC_ACQUIRE)) return;
    BufferSlot **link=buffer_bucket(mdl);
    BufferPool *release=NULL;
    AcquireSRWLockExclusive(&ndis_buffer_state.lock);
    while (*link && (*link)->mdl!=mdl) link=&(*link)->next;
    if (*link) {
        BufferSlot *slot=*link;
        *link=slot->next;
        BufferPool *pool=slot->owner;
        __atomic_sub_fetch(&ndis_buffer_state.active,1,__ATOMIC_RELEASE);
        if (!--pool->used && pool->closing) release=pool;
    }
    ReleaseSRWLockExclusive(&ndis_buffer_state.lock);
    if (release) ExFreePoolWithTag(release,buffer_tag);
}

void API NdisFreeBuffer(PMDL mdl) {
    guest_IoFreeMdl(mdl);
}

void API NdisCopyBuffer(NTSTATUS *status,PMDL *result,BufferPool *pool,PMDL source,UINT offset,UINT length) {
    *status=STATUS_UNSUCCESSFUL;
    *result=NULL;
    if (offset>source->ByteCount || !length || length>source->ByteCount-offset) return;
    uintptr_t start=(uintptr_t)MmGetMdlVirtualAddress(source);
    if (offset>UINTPTR_MAX-start) return;
    void *address=(void *)(start+offset);
    PMDL mdl=allocate_buffer_mdl(pool,address,length);
    if (!mdl) return;
    guest_IoBuildPartialMdl(source,mdl,address,length);
    *result=mdl;
    *status=STATUS_SUCCESS;
}

static PMDL allocate_nonpaged_buffer(BufferPool *pool,void *address,ULONG length) {
    PMDL mdl=allocate_buffer_mdl(pool,address,length);
    if (mdl) MmBuildMdlForNonPagedPool(mdl);
    return mdl;
}

void API NdisAllocateBuffer(NTSTATUS *status,PMDL *result,BufferPool *pool,void *address,UINT length) {
    *result=allocate_nonpaged_buffer(pool,address,length);
    *status=*result?STATUS_SUCCESS:STATUS_UNSUCCESSFUL;
}

PMDL API NdisAllocateMdl(void *ndis_handle,void *address,ULONG length) {
    (void)ndis_handle; /* 呼叫者的 NDIS 註冊上下文；配置歸屬此客體的核心集區。 */
    return allocate_nonpaged_buffer(NULL,address,length);
}

void API NdisFreeMdl(PMDL mdl) {
    guest_IoFreeMdl(mdl);
}
