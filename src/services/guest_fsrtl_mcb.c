/* 客體池保存有序的連續區段。每個記錄的起點是前一個記錄的終點，洞也有自己的索引。 */
#include <stdint.h>
#include <stddef.h>

typedef uint64_t Block;
typedef uint32_t Status;
typedef uint8_t Boolean;
typedef struct { Block end, lbn; } Run;
typedef struct {
    uint32_t capacity, count;
    uint16_t pool, flags;
    Run *runs;
} Base;
typedef struct { void *lock; Base base; } Large;
#define API __declspec(dllexport) __stdcall
#define IMPORT __declspec(dllimport)
IMPORT void *__stdcall ExAllocatePoolWithTag(unsigned, size_t, unsigned);
IMPORT void __stdcall ExFreePoolWithTag(void *, unsigned);
IMPORT void __stdcall AcquireSRWLockExclusive(void *);
IMPORT void __stdcall ReleaseSRWLockExclusive(void *);
IMPORT __declspec(noreturn) void __stdcall RtlRaiseStatus(Status);
enum { tag=0x62634d46, ok=0, conflict=0xc0000001U, no_memory=0xc000009aU, raise_on_failure=1 };
#define HOLE UINT64_MAX
#define LIMIT (UINT64_C(1) << 63)

static Status reserve(Base *m, uint64_t need) {
    if (need<=m->capacity) return ok;
    uint64_t capacity=m->capacity?(uint64_t)m->capacity*2:8;
    if (capacity<need) capacity=need;
    if (capacity>UINT32_MAX || capacity>SIZE_MAX/sizeof(Run)) capacity=need;
    if (capacity>UINT32_MAX || capacity>SIZE_MAX/sizeof(Run)) return no_memory;
    Run *runs=ExAllocatePoolWithTag(m->pool,(size_t)capacity*sizeof(Run),tag);
    if (!runs) return no_memory;
    for (uint32_t i=0;i<m->count;++i) runs[i]=m->runs[i];
    if (m->runs) ExFreePoolWithTag(m->runs,tag);
    m->runs=runs;
    m->capacity=(uint32_t)capacity;
    return ok;
}

static Boolean checked(Status status, unsigned flags) {
    if (status==no_memory && (flags&raise_on_failure)) RtlRaiseStatus(status);
    return status==ok;
}

static Status initialize(Base *m,unsigned pool,unsigned flags) {
    m->pool=(uint16_t)pool; m->flags=(uint16_t)flags;
    m->runs=NULL; m->capacity=0; m->count=0;
    return reserve(m,1);
}

Boolean API FsRtlInitializeBaseMcbEx(Base *m,unsigned pool,uint16_t flags) {
    return checked(initialize(m,pool,flags),flags);
}
void API FsRtlInitializeBaseMcb(Base *m,unsigned pool) {
    (void)FsRtlInitializeBaseMcbEx(m,pool,raise_on_failure);
}
void API FsRtlUninitializeBaseMcb(Base *m) {
    if (m->runs) ExFreePoolWithTag(m->runs,tag);
    m->runs=NULL; m->count=0; m->capacity=0;
}
void API FsRtlResetBaseMcb(Base *m) { m->count=0; }
static Block start(const Base *m,uint32_t i) { return i?m->runs[i-1].end:0; }
static uint32_t find(const Base *m,Block v) {
    uint32_t lo=0, hi=m->count;
    while (lo<hi) {
        uint32_t mid=lo+(hi-lo)/2;
        if (v<m->runs[mid].end) hi=mid; else lo=mid+1;
    }
    return lo;
}
static Block mapped(const Base *m,uint32_t i,Block v) {
    return m->runs[i].lbn==HOLE?HOLE:m->runs[i].lbn+(v-start(m,i));
}
static void insert(Base *m,uint32_t i,Run value) {
    for (uint32_t j=m->count;j>i;--j) m->runs[j]=m->runs[j-1];
    m->runs[i]=value;
    ++m->count;
}
/* 呼叫者先一次保留所有切割所需的空間，配置失敗時原表完全不變。 */
static uint32_t cut(Base *m,Block v) {
    uint32_t i=find(m,v);
    if (i<m->count && start(m,i)<v) {
        Run right={m->runs[i].end,mapped(m,i,v)};
        m->runs[i].end=v;
        insert(m,i+1,right);
        ++i;
    }
    return i;
}
static unsigned inside(const Base *m,Block v) {
    uint32_t i=find(m,v);
    return i<m->count && start(m,i)<v;
}
static void compact(Base *m) {
    uint32_t used=0;
    Block begin=0, prior_start=0;
    for (uint32_t i=0;i<m->count;++i) {
        Run run=m->runs[i];
        Block prior=used?m->runs[used-1].lbn:0;
        if (used && (prior==HOLE?run.lbn==HOLE:run.lbn==prior+(begin-prior_start))) {
            m->runs[used-1].end=run.end;
        } else {
            m->runs[used++]=run;
            prior_start=begin;
        }
        begin=run.end;
    }
    if (used && m->runs[used-1].lbn==HOLE) --used;
    m->count=used;
}

static Status add(Base *m,Block v,Block l,Block n) {
    if (v>=LIMIT || !l || l>=LIMIT || !n || n>=LIMIT || n>LIMIT-v || n>LIMIT-l) return conflict;
    Block end=v+n;
    uint32_t first=find(m,v);
    for (uint32_t i=first;i<m->count && start(m,i)<end;++i) {
        Block at=start(m,i)>v?start(m,i):v;
        if (m->runs[i].lbn!=HOLE && mapped(m,i,at)!=l+(at-v)) return conflict;
    }
    if (first<m->count && m->runs[first].end>=end && mapped(m,first,v)==l) return ok;
    Block old_end=start(m,m->count);
    unsigned extra=inside(m,v)+inside(m,end)+(end>old_end)+(v>old_end);
    Status status=reserve(m,(uint64_t)m->count+extra);
    if (status!=ok) return status;
    if (end>old_end) m->runs[m->count++]=(Run){end,HOLE};
    uint32_t from=cut(m,v), to=cut(m,end);
    m->runs[from]=(Run){end,l};
    uint32_t dest=from+1;
    for (uint32_t i=to;i<m->count;++i) m->runs[dest++]=m->runs[i];
    m->count=dest;
    compact(m);
    return ok;
}
Status API FsRtlAddBaseMcbEntryEx(Base *m,Block v,Block l,Block n) {
    Status status=add(m,v,l,n);
    (void)checked(status,m->flags);
    return status;
}
Boolean API FsRtlAddBaseMcbEntry(Base *m,Block v,Block l,Block n) {
    return FsRtlAddBaseMcbEntryEx(m,v,l,n)==ok;
}
void API FsRtlTruncateBaseMcb(Base *m,Block v) {
    uint32_t i=find(m,v);
    if (i==m->count) return;
    if (start(m,i)<v && m->runs[i].lbn!=HOLE) m->runs[i++].end=v;
    if (i && m->runs[i-1].lbn==HOLE) --i;
    m->count=i;
}
static Status remove_range(Base *m,Block v,Block n) {
    Block end=start(m,m->count);
    if (v>=end || !n || n>=LIMIT) return ok;
    if (n>=end-v) { FsRtlTruncateBaseMcb(m,v); return ok; }
    uint32_t i=find(m,v);
    if (m->runs[i].lbn==HOLE && v+n<=m->runs[i].end) return ok;
    Status status=reserve(m,(uint64_t)m->count+inside(m,v)+inside(m,v+n));
    if (status!=ok) return status;
    uint32_t from=cut(m,v), to=cut(m,v+n);
    for (i=from;i<to;++i) m->runs[i].lbn=HOLE;
    compact(m);
    return ok;
}
Boolean API FsRtlRemoveBaseMcbEntry(Base *m,Block v,Block n) { return checked(remove_range(m,v,n),m->flags); }
static Status split(Base *m,Block v,Block amount) {
    Block end=start(m,m->count);
    if (v>=LIMIT || amount>=LIMIT) return conflict;
    if (v>=end || !amount) return ok;
    if (amount>LIMIT-end) return conflict;
    Status status=reserve(m,(uint64_t)m->count+inside(m,v)+1);
    if (status!=ok) return status;
    uint32_t from=cut(m,v);
    insert(m,from,(Run){v+amount,HOLE});
    for (uint32_t i=from+1;i<m->count;++i) m->runs[i].end+=amount;
    compact(m);
    return ok;
}
Boolean API FsRtlSplitBaseMcb(Base *m,Block v,Block amount) { return checked(split(m,v,amount),m->flags); }
uint32_t API FsRtlNumberOfRunsInBaseMcb(Base *m) { return m->count; }
Boolean API FsRtlLookupBaseMcbEntry(Base *m,Block v,Block *l,Block *remaining,Block *first,Block *length,uint32_t *index) {
    uint32_t i=find(m,v);
    if (i==m->count) return 0;
    if (l) *l=mapped(m,i,v);
    if (remaining) *remaining=m->runs[i].end-v;
    if (first) *first=m->runs[i].lbn;
    if (length) *length=m->runs[i].end-start(m,i);
    if (index) *index=i;
    return 1;
}
Boolean API FsRtlGetNextBaseMcbEntry(Base *m,uint32_t i,Block *v,Block *l,Block *n) {
    if (i>=m->count) return 0;
    Block begin=start(m,i);
    *v=begin; *l=m->runs[i].lbn; *n=m->runs[i].end-begin;
    return 1;
}
Boolean API FsRtlLookupLastBaseMcbEntryAndIndex(Base *m,Block *v,Block *l,uint32_t *index) {
    if (!m->count) return 0;
    uint32_t i=m->count-1;
    Block last=m->runs[i].end-1;
    *v=last; *l=mapped(m,i,last);
    if (index) *index=i;
    return 1;
}
Boolean API FsRtlLookupLastBaseMcbEntry(Base *m,Block *v,Block *l) {
    return FsRtlLookupLastBaseMcbEntryAndIndex(m,v,l,NULL);
}
void API FsRtlInitializeLargeMcb(Large *m,unsigned pool) {
    m->lock=ExAllocatePoolWithTag(pool,sizeof(void *),tag);
    if (!m->lock) RtlRaiseStatus(no_memory);
    *(uintptr_t *)m->lock=0;
    if (initialize(&m->base,pool,raise_on_failure)!=ok) {
        ExFreePoolWithTag(m->lock,tag); m->lock=NULL;
        RtlRaiseStatus(no_memory);
    }
}
void API FsRtlUninitializeLargeMcb(Large *m) {
    FsRtlUninitializeBaseMcb(&m->base);
    ExFreePoolWithTag(m->lock,tag);
    m->lock=NULL;
}
void API FsRtlResetLargeMcb(Large *m,Boolean synchronized) {
    if (!synchronized) AcquireSRWLockExclusive(m->lock);
    FsRtlResetBaseMcb(&m->base);
    if (!synchronized) ReleaseSRWLockExclusive(m->lock);
}

/* 先歸還鎖再傳遞配置例外。Base 入口由呼叫端同步，Large 與舊 MCB 則共用這把鎖。 */
Boolean API FsRtlAddLargeMcbEntry(Large *m,Block v,Block l,Block n) {
    AcquireSRWLockExclusive(m->lock);
    Status s=add(&m->base,v,l,n);
    ReleaseSRWLockExclusive(m->lock);
    return checked(s,raise_on_failure);
}
void API FsRtlRemoveLargeMcbEntry(Large *m,Block v,Block n) {
    AcquireSRWLockExclusive(m->lock);
    Status s=remove_range(&m->base,v,n);
    ReleaseSRWLockExclusive(m->lock);
    (void)checked(s,raise_on_failure);
}
Boolean API FsRtlSplitLargeMcb(Large *m,Block v,Block amount) {
    AcquireSRWLockExclusive(m->lock);
    Status s=split(&m->base,v,amount);
    ReleaseSRWLockExclusive(m->lock);
    return checked(s,raise_on_failure);
}
void API FsRtlTruncateLargeMcb(Large *m,Block v) {
    AcquireSRWLockExclusive(m->lock);
    FsRtlTruncateBaseMcb(&m->base,v);
    ReleaseSRWLockExclusive(m->lock);
}
uint32_t API FsRtlNumberOfRunsInLargeMcb(Large *m) {
    AcquireSRWLockExclusive(m->lock);
    uint32_t count=m->base.count;
    ReleaseSRWLockExclusive(m->lock);
    return count;
}
Boolean API FsRtlLookupLargeMcbEntry(Large *m,Block v,Block *l,Block *remaining,Block *first,Block *length,uint32_t *i) {
    AcquireSRWLockExclusive(m->lock);
    Block logical,left,base,length_in_run;
    uint32_t index;
    Boolean found=FsRtlLookupBaseMcbEntry(&m->base,v,&logical,&left,&base,&length_in_run,&index);
    ReleaseSRWLockExclusive(m->lock);
    if (found) {
        if (l) *l=logical;
        if (remaining) *remaining=left;
        if (first) *first=base;
        if (length) *length=length_in_run;
        if (i) *i=index;
    }
    return found;
}
Boolean API FsRtlGetNextLargeMcbEntry(Large *m,uint32_t i,Block *v,Block *l,Block *n) {
    AcquireSRWLockExclusive(m->lock);
    Block begin,logical,length;
    Boolean found=FsRtlGetNextBaseMcbEntry(&m->base,i,&begin,&logical,&length);
    ReleaseSRWLockExclusive(m->lock);
    if (found) { *v=begin; *l=logical; *n=length; }
    return found;
}
Boolean API FsRtlLookupLastLargeMcbEntryAndIndex(Large *m,Block *v,Block *l,uint32_t *i) {
    AcquireSRWLockExclusive(m->lock);
    Block last,logical;
    uint32_t index;
    Boolean found=FsRtlLookupLastBaseMcbEntryAndIndex(&m->base,&last,&logical,&index);
    ReleaseSRWLockExclusive(m->lock);
    if (found) { *v=last; *l=logical; if (i) *i=index; }
    return found;
}
Boolean API FsRtlLookupLastLargeMcbEntry(Large *m,Block *v,Block *l) {
    return FsRtlLookupLastLargeMcbEntryAndIndex(m,v,l,NULL);
}
void API FsRtlInitializeMcb(Large *m,unsigned pool) { FsRtlInitializeLargeMcb(m,pool); }
void API FsRtlUninitializeMcb(Large *m) { FsRtlUninitializeLargeMcb(m); }
void API FsRtlTruncateMcb(Large *m,uint32_t v) { FsRtlTruncateLargeMcb(m,v); }
uint32_t API FsRtlNumberOfRunsInMcb(Large *m) { return FsRtlNumberOfRunsInLargeMcb(m); }
Boolean API FsRtlAddMcbEntry(Large *m,uint32_t v,uint32_t l,uint32_t n) { return FsRtlAddLargeMcbEntry(m,v,l,n); }
void API FsRtlRemoveMcbEntry(Large *m,uint32_t v,uint32_t n) { FsRtlRemoveLargeMcbEntry(m,v,n); }
Boolean API FsRtlLookupMcbEntry(Large *m,uint32_t v,uint32_t *l,uint32_t *n,uint32_t *i) {
    Block logical,length;
    if (!FsRtlLookupLargeMcbEntry(m,v,&logical,&length,NULL,NULL,i)) return 0;
    *l=(uint32_t)logical;
    if (n) *n=(uint32_t)length;
    return 1;
}
Boolean API FsRtlGetNextMcbEntry(Large *m,uint32_t i,uint32_t *v,uint32_t *l,uint32_t *n) {
    Block virtual_block,logical,length;
    if (!FsRtlGetNextLargeMcbEntry(m,i,&virtual_block,&logical,&length)) return 0;
    *v=(uint32_t)virtual_block; *l=(uint32_t)logical; *n=(uint32_t)length;
    return 1;
}
Boolean API FsRtlLookupLastMcbEntry(Large *m,uint32_t *v,uint32_t *l) {
    Block virtual_block,logical;
    if (!FsRtlLookupLastLargeMcbEntry(m,&virtual_block,&logical)) return 0;
    *v=(uint32_t)virtual_block; *l=(uint32_t)logical;
    return 1;
}
