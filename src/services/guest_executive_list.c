/* WDK 串列、spin lock 及 zone 的儲存空間都由客體驅動提供。 */
#include <stdint.h>
#include <stddef.h>

#ifdef __i386__
#define NTAPI __attribute__((stdcall))
#define FAST __attribute__((fastcall))
#define LABEL(name) "_" #name
#else
#define NTAPI
#define FAST
#define LABEL(name) #name
#endif
/* COFF 內部使用一個固定標籤，PE 的公開名稱不帶呼叫慣例的裝飾。 */
#define API(type, abi, name, args) type abi name args __asm__(LABEL(name)); type abi name args

#include "guest_fsrtl_names.inc"
#include "guest_fsrtl_legal.inc"
#include "guest_rtl_dos83.inc"

typedef struct Link { struct Link *next; } Link;
typedef struct List { struct List *next, *prev; } List;
typedef uintptr_t SpinLock;
typedef struct { Link free, segments; uint32_t block, total; } Zone;
typedef struct { Link link; void *reserved; } Segment;
enum { invalid_parameter = 0xc000000du };

static void acquire(SpinLock *lock) {
    while (__atomic_exchange_n(lock, 1, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(lock, __ATOMIC_RELAXED)) __builtin_ia32_pause();
    }
}
static void release(SpinLock *lock) { __atomic_store_n(lock, 0, __ATOMIC_RELEASE); }

/* 核心與驅動直接共用呼叫端的計數與 spin lock。無號算術保留二補數溢位。 */
API(uint64_t,NTAPI,ExInterlockedAddLargeInteger,(uint64_t *value, uint64_t increment, SpinLock *lock)) {
    acquire(lock);
    uint64_t previous=*value;
    *value=previous+increment;
    release(lock);
    return previous;
}
API(uint32_t,FAST,ExInterlockedAddUlong,(uint32_t *value, uint32_t increment, SpinLock *lock)) {
    acquire(lock);
    uint32_t previous=__atomic_fetch_add(value,increment,__ATOMIC_SEQ_CST);
    release(lock);
    return previous;
}

#ifdef __i386__
/* x86 的 INTERLOCKED_RESULT 使用 EFLAGS 的 SF/ZF 位元移至最高位元組。 */
static uint32_t update_counter(uint32_t *value, uint32_t delta) {
    uint32_t updated=__atomic_add_fetch(value,delta,__ATOMIC_SEQ_CST);
    if (!updated) return 0x4000;
    return (updated >> 16) & 0x8000;
}
API(uint32_t,FAST,Exfi386InterlockedIncrementLong,(uint32_t *value)) { return update_counter(value,1); }
API(uint32_t,FAST,Exfi386InterlockedDecrementLong,(uint32_t *value)) { return update_counter(value,UINT32_MAX); }
API(uint32_t,FAST,Exfi386InterlockedExchangeUlong,(uint32_t *value, uint32_t replacement)) {
    return __atomic_exchange_n(value,replacement,__ATOMIC_SEQ_CST);
}
API(uint32_t,NTAPI,ExInterlockedIncrementLong,(uint32_t *value, SpinLock *lock)) {
    if (lock) acquire(lock);
    uint32_t result=Exfi386InterlockedIncrementLong(value);
    if (lock) release(lock);
    return result;
}
API(uint32_t,NTAPI,ExInterlockedDecrementLong,(uint32_t *value, SpinLock *lock)) {
    if (lock) acquire(lock);
    uint32_t result=Exfi386InterlockedDecrementLong(value);
    if (lock) release(lock);
    return result;
}
API(uint32_t,NTAPI,ExInterlockedExchangeUlong,(uint32_t *value, uint32_t replacement, SpinLock *lock)) {
    if (lock) acquire(lock);
    uint32_t result=Exfi386InterlockedExchangeUlong(value,replacement);
    if (lock) release(lock);
    return result;
}
API(uint32_t,NTAPI,Exi386InterlockedIncrementLong,(uint32_t *value, SpinLock *lock)) {
    return ExInterlockedIncrementLong(value,lock);
}
API(uint32_t,NTAPI,Exi386InterlockedDecrementLong,(uint32_t *value, SpinLock *lock)) {
    return ExInterlockedDecrementLong(value,lock);
}
API(uint32_t,NTAPI,Exi386InterlockedExchangeUlong,(uint32_t *value, uint32_t replacement, SpinLock *lock)) {
    return ExInterlockedExchangeUlong(value,replacement,lock);
}
API(uint32_t,FAST,ExfInterlockedAddUlong,(uint32_t *value, uint32_t increment, SpinLock *lock)) {
    return ExInterlockedAddUlong(value,increment,lock);
}
API(void,FAST,ExInterlockedAddLargeStatistic,(uint64_t *value, uint32_t increment)) {
    (void)__atomic_fetch_add(value,(uint64_t)increment,__ATOMIC_SEQ_CST);
}
#endif

static Link *push(Link *head, Link *entry) {
    Link *old=head->next;
    entry->next=old;
    head->next=entry;
    return old;
}
API(Link *,NTAPI,ExInterlockedPushEntryList,(Link *head, Link *entry, SpinLock *lock)) {
    acquire(lock);
    Link *old=push(head,entry);
    release(lock);
    return old;
}
API(Link *,NTAPI,ExInterlockedPopEntryList,(Link *head, SpinLock *lock)) {
    acquire(lock);
    Link *old=head->next;
    if (old) head->next=old->next;
    release(lock);
    return old;
}

static List *insert(List *head, List *entry, SpinLock *lock, int tail) {
    acquire(lock);
    List *next=tail?head:head->next;
    List *prev=next->prev;
    entry->next=next;
    entry->prev=prev;
    next->prev=prev->next=entry;
    List *old=tail?prev:next;
    release(lock);
    return old==head?NULL:old;
}
API(List *,NTAPI,ExInterlockedInsertHeadList,(List *head, List *entry, SpinLock *lock)) {
    return insert(head,entry,lock,0);
}
API(List *,NTAPI,ExInterlockedInsertTailList,(List *head, List *entry, SpinLock *lock)) {
    return insert(head,entry,lock,1);
}
API(List *,NTAPI,ExInterlockedRemoveHeadList,(List *head, SpinLock *lock)) {
    acquire(lock);
    List *old=head->next;
    if (old!=head) {
        head->next=old->next;
        old->next->prev=head;
    }
    release(lock);
    return old==head?NULL:old;
}

static int valid_segment(const Segment *segment, uint32_t block, uint32_t size) {
    return segment && !((uintptr_t)segment&7) && !(size&7) && size>=sizeof(Segment) &&
           block>=sizeof(Link) && !(block&7) && block<=size;
}
static uint32_t add_segment(Zone *zone, Segment *segment, uint32_t size) {
    uint32_t count=(size-(uint32_t)sizeof(*segment))/zone->block;
    uint32_t used=(uint32_t)sizeof(*segment)+count*zone->block;
    if (UINT32_MAX-zone->total<used) return invalid_parameter;
    push(&zone->segments,&segment->link);
    unsigned char *block=(unsigned char *)(segment+1);
    for (uint32_t i=0;i<count;++i,block+=zone->block) push(&zone->free,(Link *)block);
    zone->total+=used;
    return 0;
}
API(uint32_t,NTAPI,ExInitializeZone,(Zone *zone, uint32_t block, Segment *segment, uint32_t size)) {
    if (!zone || !valid_segment(segment,block,size)) return invalid_parameter;
    *zone=(Zone){{NULL},{NULL},block,0};
    segment->reserved=NULL;
    return add_segment(zone,segment,size);
}
API(uint32_t,NTAPI,ExExtendZone,(Zone *zone, Segment *segment, uint32_t size)) {
    if (!zone || !valid_segment(segment,zone->block,size)) return invalid_parameter;
    return add_segment(zone,segment,size);
}
API(uint32_t,NTAPI,ExInterlockedExtendZone,(Zone *zone, Segment *segment, uint32_t size, SpinLock *lock)) {
    acquire(lock);
    uint32_t status=ExExtendZone(zone,segment,size);
    release(lock);
    return status;
}

#ifdef __i386__
/* 舊式 SList 呼叫以 ECX/EDX 傳參。序號、深度與 ABA 比較交換沿用既有 RTL 標頭實作。 */
__declspec(dllimport) void *NTAPI RtlInterlockedFlushSList(void *head);
__declspec(dllimport) void *NTAPI RtlInterlockedPopEntrySList(void *head);
__declspec(dllimport) void *NTAPI RtlInterlockedPushEntrySList(void *head,void *entry);

API(void *,FAST,ExInterlockedFlushSList,(void *head)) { return RtlInterlockedFlushSList(head); }
API(void *,FAST,InterlockedPopEntrySList,(void *head)) { return RtlInterlockedPopEntrySList(head); }
API(void *,FAST,InterlockedPushEntrySList,(void *head,void *entry)) { return RtlInterlockedPushEntrySList(head,entry); }
API(void *,FAST,ExInterlockedPopEntrySList,(void *head, SpinLock *unused)) {
    (void)unused;return RtlInterlockedPopEntrySList(head);
}
API(void *,FAST,ExInterlockedPushEntrySList,(void *head,void *entry,SpinLock *unused)) {
    (void)unused;return RtlInterlockedPushEntrySList(head,entry);
}
API(List *,FAST,ExfInterlockedInsertHeadList,(List *head,List *entry,SpinLock *lock)) {
    return insert(head,entry,lock,0);
}
API(List *,FAST,ExfInterlockedInsertTailList,(List *head,List *entry,SpinLock *lock)) {
    return insert(head,entry,lock,1);
}
API(List *,FAST,ExfInterlockedRemoveHeadList,(List *head,SpinLock *lock)) {
    return ExInterlockedRemoveHeadList(head,lock);
}
API(Link *,FAST,ExfInterlockedPushEntryList,(Link *head,Link *entry,SpinLock *lock)) {
    return ExInterlockedPushEntryList(head,entry,lock);
}
API(Link *,FAST,ExfInterlockedPopEntryList,(Link *head,SpinLock *lock)) {
    return ExInterlockedPopEntryList(head,lock);
}
#endif
