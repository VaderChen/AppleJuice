/* NDIS 5 的緩衝區就是客體 MDL。直接使用 WDK 相容標頭，已有系統映射時全程在客體內執行。 */
#include <ddk/wdm.h>
typedef unsigned int UINT;
#include <stdint.h>

#define API __declspec(dllexport) NTAPI

/* NDIS_PACKET 的公開 Private 前綴，依客體指標寬度排列。 */
typedef struct {
    UINT physical_count, total_length;
    PMDL head, tail;
    PVOID pool;
    UINT count;
    ULONG flags;
    BOOLEAN valid_counts;
    UCHAR packet_flags;
    USHORT oob_offset;
} Packet;

/* NdisPacketOobOffset 包含呼叫端的 ProtocolReserved，兩個封包的偏移可不同。 */
typedef struct {
    ULONGLONG time_to_send, time_received;
    UINT header_size, media_info_size;
    void *media_info;
    NTSTATUS status;
} PacketOob;
enum { cancel_id_slot=8, per_packet_slots=12 };
typedef struct { void *slots[per_packet_slots]; } PacketExtension;

static PacketOob *packet_oob(Packet *packet) {
    return (PacketOob *)((UCHAR *)packet+packet->oob_offset);
}

static PacketExtension *packet_extension(Packet *packet) {
    return (PacketExtension *)(packet_oob(packet)+1);
}

void *API NdisGetPoolFromPacket(Packet *packet) {
    return packet->pool;
}

void *API NdisGetPacketCancelId(Packet *packet) {
    return packet_extension(packet)->slots[cancel_id_slot];
}

void API NdisSetPacketCancelId(Packet *packet, void *id) {
    packet_extension(packet)->slots[cancel_id_slot]=id;
}

void API NdisSetPacketStatus(Packet *packet, NTSTATUS status, void *handle, ULONG code) {
    /* 公開封包只記錄 Status；Handle 與 Code 是追蹤此狀態的驅動上下文。 */
    (void)handle;
    (void)code;
    packet_oob(packet)->status=status;
}

static void copy_packet_info(Packet *dst, Packet *src) {
    PacketExtension *output=packet_extension(dst);
    const PacketExtension *input=packet_extension(src);
    for (UINT i=0;i<per_packet_slots;++i) output->slots[i]=input->slots[i];
}

void API NdisIMCopySendPerPacketInfo(Packet *dst, Packet *src) {
    copy_packet_info(dst,src);
}

void API NdisIMCopySendCompletePerPacketInfo(Packet *dst, Packet *src) {
    copy_packet_info(dst,src);
}

static void *system_address(PMDL mdl, ULONG priority, BOOLEAN safe) {
    if (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
        return mdl->MappedSystemVa;
    return MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, NULL, !safe, priority);
}

UINT API NDIS_BUFFER_TO_SPAN_PAGES(PMDL mdl) {
    if (!mdl->ByteCount) return 1;
    uintptr_t va=(uintptr_t)mdl->StartVa+mdl->ByteOffset;
    return 1+(UINT)(((uint64_t)(va&4095)+mdl->ByteCount-1)>>12);
}
void API NdisGetBufferPhysicalArraySize(PMDL mdl, UINT *count) {
    *count=NDIS_BUFFER_TO_SPAN_PAGES(mdl);
}
UINT API NdisBufferLength(PMDL mdl) { return mdl->ByteCount; }
void API NdisAdjustBufferLength(PMDL mdl, UINT length) { mdl->ByteCount=length; }
void *API NdisBufferVirtualAddress(PMDL mdl) { return system_address(mdl,HighPagePriority,FALSE); }
void API NdisQueryBufferOffset(PMDL mdl, UINT *offset, UINT *length) {
    *offset=mdl->ByteOffset;
    *length=mdl->ByteCount;
}

static void query(PMDL mdl, void **address, UINT *length, ULONG priority, BOOLEAN safe) {
    if (address) *address=system_address(mdl,priority,safe);
    *length=mdl->ByteCount;
}
void API NdisQueryBuffer(PMDL mdl, void **address, UINT *length) {
    query(mdl,address,length,HighPagePriority,FALSE);
}
void API NdisQueryBufferSafe(PMDL mdl, void **address, UINT *length, ULONG priority) {
    query(mdl,address,length,priority,TRUE);
}
static void first_buffer(Packet *packet, PMDL *first, void **address, UINT *length, UINT *total,
                         ULONG priority, BOOLEAN safe) {
    PMDL mdl=packet->head;
    *first=mdl;
    *address=mdl?system_address(mdl,priority,safe):NULL;
    *length=mdl?mdl->ByteCount:0;
    UINT sum=0;
    for (;mdl;mdl=mdl->Next) sum+=mdl->ByteCount;
    *total=sum;
}
void API NdisGetFirstBufferFromPacket(Packet *packet, PMDL *first, void **address, UINT *length, UINT *total) {
    first_buffer(packet,first,address,length,total,HighPagePriority,FALSE);
}
void API NdisGetFirstBufferFromPacketSafe(Packet *packet, PMDL *first, void **address, UINT *length, UINT *total,
                                          ULONG priority) {
    first_buffer(packet,first,address,length,total,priority,TRUE);
}

void API NdisUnchainBufferAtFront(Packet *packet, PMDL *result) {
    PMDL first=packet->head;
    *result=first;
    if (!first) return;
    packet->head=first->Next;
    if (!packet->head) packet->tail=NULL;
    first->Next=NULL;
    packet->valid_counts=FALSE;
}
void API NdisUnchainBufferAtBack(Packet *packet, PMDL *result) {
    PMDL last=packet->head, previous=NULL;
    while (last && last->Next) { previous=last; last=last->Next; }
    *result=last;
    if (!last) return;
    if (previous) previous->Next=NULL;
    else packet->head=NULL;
    packet->tail=previous;
    packet->valid_counts=FALSE;
}

typedef struct { PMDL mdl; UINT offset; } Cursor;
static void advance(Cursor *cursor) {
    while (cursor->mdl && cursor->offset>=cursor->mdl->ByteCount) {
        cursor->offset-=cursor->mdl->ByteCount;
        cursor->mdl=cursor->mdl->Next;
    }
}
static void copy_packet(Packet *destination, UINT dest_offset, UINT length, Packet *source, UINT src_offset,
                        UINT *copied, ULONG priority, BOOLEAN safe) {
    Cursor dst={destination->head,dest_offset}, src={source->head,src_offset};
    UINT done=0;
    while (done<length) {
        advance(&dst);
        advance(&src);
        if (!dst.mdl || !src.mdl) break;
        UINT n=length-done;
        if (n>dst.mdl->ByteCount-dst.offset) n=dst.mdl->ByteCount-dst.offset;
        if (n>src.mdl->ByteCount-src.offset) n=src.mdl->ByteCount-src.offset;
        UCHAR *out=system_address(dst.mdl,priority,safe);
        UCHAR *in=system_address(src.mdl,priority,safe);
        if (!out || !in) break;
        for (UINT i=0;i<n;++i) out[dst.offset+i]=in[src.offset+i];
        dst.offset+=n;
        src.offset+=n;
        done+=n;
    }
    *copied=done;
}
void API NdisCopyFromPacketToPacket(Packet *destination, UINT dest_offset, UINT length, Packet *source,
                                    UINT src_offset, UINT *copied) {
    copy_packet(destination,dest_offset,length,source,src_offset,copied,HighPagePriority,FALSE);
}
void API NdisCopyFromPacketToPacketSafe(Packet *destination, UINT dest_offset, UINT length, Packet *source,
                                        UINT src_offset, UINT *copied, ULONG priority) {
    copy_packet(destination,dest_offset,length,source,src_offset,copied,priority,TRUE);
}

#include "guest_ndis_packet_pool.inc"

static void detach_buffer(PMDL mdl);
#include "guest_kernel_mdl.inc"
#include "guest_ndis_buffer_pool.inc"

#include "netio_interface_name.h"

static unsigned guest_luid_name(const uint64_t *luid, void *output, SIZE_T length, unsigned wide) {
    char name[32];
    if(!luid || !output)return 87;
    unsigned count=netio_format_name(*luid,name);
    if(!count)return 87;
    if(length<count)return 8;
    for(unsigned i=0;i<count;i++){
        if(wide)((WCHAR *)output)[i]=(WCHAR)name[i];
        else ((char *)output)[i]=name[i];
    }
    return 0;
}

static unsigned guest_name_luid(const void *input, uint64_t *luid, unsigned wide) {
    char name[257];
    if(!luid)return 87;
    uint64_t result=0;
    if(input)for(unsigned i=0;i<sizeof name;i++){
        unsigned c=wide?((const WCHAR *)input)[i]:((const unsigned char *)input)[i];
        if(c>127)break;
        name[i]=(char)c;
        if(!c){result=netio_parse_name(name);break;}
    }
    *luid=result;
    return result?0:123;
}

#define NETIO_NAME_ABI(module,kernel,suffix,wide,unit) \
uint32_t API guest_##module##_ConvertInterfaceLuidToName##suffix(const uint64_t *luid,unit *name,SIZE_T length){ \
    return netio_identity_status(kernel,guest_luid_name(luid,name,length,wide)); \
} \
uint32_t API guest_##module##_ConvertInterfaceNameToLuid##suffix(const unit *name,uint64_t *luid){ \
    return netio_identity_status(kernel,guest_name_luid(name,luid,wide)); \
}
NETIO_NAME_ABI(netio,1,A,0,char)
NETIO_NAME_ABI(netio,1,W,1,WCHAR)
NETIO_NAME_ABI(iphlp,0,A,0,char)
NETIO_NAME_ABI(iphlp,0,W,1,WCHAR)
#undef NETIO_NAME_ABI

#include "netio_mib.h"

void API guest_InitializeIpInterfaceEntry(uint8_t *row) {
    netio_initialize_ip_interface(row);
}
void API guest_InitializeUnicastIpAddressEntry(uint8_t *row) {
    netio_initialize_unicast(row);
}
void API guest_InitializeIpForwardEntry(uint8_t *row) {
    netio_initialize_forward(row);
}
