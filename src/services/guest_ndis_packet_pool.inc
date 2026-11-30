/* NDIS 5 封包池。一般描述元在建池時配置，超額描述元在用盡一般配額時取得。 */
__declspec(dllimport) void NTAPI AcquireSRWLockExclusive(void *);
__declspec(dllimport) void NTAPI ReleaseSRWLockExclusive(void *);

typedef struct PacketSlot { struct PacketSlot *next; } PacketSlot;
typedef struct {
    void *lock;
    PacketSlot *free_list;
    UINT normal, limit, used, packet_size, protocol_id;
    USHORT oob_offset;
    BOOLEAN closing;
} PacketPool;

static const ULONG packet_tag=0x506b644e; /* NdkP */
static const NTSTATUS no_packet_resources=(NTSTATUS)0xc000009a;

static uint64_t packet_oob_offset(UINT reserved) {
    /* NDIS_PACKET.Private 之後是 4 個 MAC 及 2 個 NDIS 保留指標，再接 ProtocolReserved。 */
    uint64_t end=sizeof(Packet)+6*sizeof(void *)+(uint64_t)reserved;
    return (end+7)&~UINT64_C(7);
}

UINT API NdisPacketSize(UINT reserved) {
    uint64_t size=packet_oob_offset(reserved)+sizeof(PacketOob)+sizeof(PacketExtension);
    return size>UINT32_MAX?0:(UINT)size;
}

static void free_slots(PacketSlot *slot) {
    while (slot) {
        PacketSlot *next=slot->next;
        ExFreePoolWithTag(slot,packet_tag);
        slot=next;
    }
}

void API NdisAllocatePacketPoolEx(NTSTATUS *status,void **handle,UINT normal,UINT overflow,UINT reserved) {
    *status=no_packet_resources;
    *handle=NULL;
    uint64_t offset=packet_oob_offset(reserved);
    if (normal>UINT16_MAX || offset>UINT16_MAX) return;
    PacketPool *pool=ExAllocatePoolWithTag(NonPagedPool,sizeof(*pool),packet_tag);
    if (!pool) return;
    pool->normal=normal;
    pool->limit=normal+(overflow>UINT16_MAX-normal?UINT16_MAX-normal:overflow);
    pool->packet_size=NdisPacketSize(reserved);
    pool->oob_offset=(USHORT)offset;
    pool->lock=NULL;
    pool->free_list=NULL;
    pool->used=0;
    pool->protocol_id=0;
    pool->closing=FALSE;
    for (UINT i=0;i<normal;++i) {
        PacketSlot *slot=ExAllocatePoolWithTag(NonPagedPool,pool->packet_size,packet_tag);
        if (!slot) {
            free_slots(pool->free_list);
            ExFreePoolWithTag(pool,packet_tag);
            return;
        }
        slot->next=pool->free_list;
        pool->free_list=slot;
    }
    *handle=pool;
    *status=0;
}

void API NdisAllocatePacketPool(NTSTATUS *status,void **handle,UINT normal,UINT reserved) {
    NdisAllocatePacketPoolEx(status,handle,normal,0,reserved);
}

void API NdisSetPacketPoolProtocolId(PacketPool *pool,UINT id) {
    __atomic_store_n(&pool->protocol_id,id&15,__ATOMIC_RELAXED);
}

UINT API NdisPacketPoolUsage(PacketPool *pool) {
    return __atomic_load_n(&pool->used,__ATOMIC_RELAXED);
}

static void allocate_packet(NTSTATUS *status,Packet **out,PacketPool *pool,BOOLEAN lock) {
    *status=no_packet_resources;
    *out=NULL;
    if (lock) AcquireSRWLockExclusive(&pool->lock);
    PacketSlot *slot=NULL;
    UINT used=NdisPacketPoolUsage(pool);
    if (!pool->closing && used<pool->limit) {
        slot=pool->free_list;
        if (slot) pool->free_list=slot->next;
        else slot=ExAllocatePoolWithTag(NonPagedPool,pool->packet_size,packet_tag);
    }
    if (slot) {
        /* 清除既有描述元內容，避免重用時繼承上一個封包的狀態、取消碼或保留指標。 */
        UCHAR *p=(UCHAR *)slot;
        for (UINT i=0;i<pool->packet_size;++i) p[i]=0;
        Packet *packet=(Packet *)slot;
        packet->pool=pool;
        packet->oob_offset=pool->oob_offset;
        packet->packet_flags=0x80; /* fPACKET_ALLOCATED_BY_NDIS */
        packet->flags=__atomic_load_n(&pool->protocol_id,__ATOMIC_RELAXED);
        __atomic_store_n(&pool->used,used+1,__ATOMIC_RELAXED);
        *out=packet;
        *status=0;
    }
    if (lock) ReleaseSRWLockExclusive(&pool->lock);
}

void API NdisAllocatePacket(NTSTATUS *status,Packet **out,PacketPool *pool) {
    allocate_packet(status,out,pool,TRUE);
}
void API NdisDprAllocatePacket(NTSTATUS *status,Packet **out,PacketPool *pool) {
    allocate_packet(status,out,pool,TRUE);
}
void API NdisDprAllocatePacketNonInterlocked(NTSTATUS *status,Packet **out,PacketPool *pool) {
    allocate_packet(status,out,pool,FALSE);
}

static void release_packet(Packet *packet,BOOLEAN lock) {
    PacketPool *pool=packet->pool;
    if (lock) AcquireSRWLockExclusive(&pool->lock);
    UINT used=NdisPacketPoolUsage(pool);
    BOOLEAN free_slot=pool->closing || used>pool->normal;
    BOOLEAN free_pool=pool->closing && used==1;
    __atomic_store_n(&pool->used,used-1,__ATOMIC_RELAXED);
    if (!free_slot) {
        PacketSlot *slot=(PacketSlot *)packet;
        slot->next=pool->free_list;
        pool->free_list=slot;
    }
    if (lock) ReleaseSRWLockExclusive(&pool->lock);
    if (free_slot) ExFreePoolWithTag(packet,packet_tag);
    if (free_pool) ExFreePoolWithTag(pool,packet_tag);
}

void API NdisFreePacket(Packet *packet) { release_packet(packet,TRUE); }
void API NdisDprFreePacket(Packet *packet) { release_packet(packet,TRUE); }
void API NdisDprFreePacketNonInterlocked(Packet *packet) { release_packet(packet,FALSE); }

void API NdisFreePacketPool(PacketPool *pool) {
    AcquireSRWLockExclusive(&pool->lock);
    pool->closing=TRUE;
    PacketSlot *slots=pool->free_list;
    pool->free_list=NULL;
    BOOLEAN empty=NdisPacketPoolUsage(pool)==0;
    ReleaseSRWLockExclusive(&pool->lock);
    free_slots(slots);
    if (empty) ExFreePoolWithTag(pool,packet_tag);
}
