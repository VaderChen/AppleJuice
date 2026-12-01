/* 在 Windows 程序 heap 上維持 C++/CX 的對齊、例外前置欄位及獨立的強／弱生命期。 */
typedef struct CxAllocation {
    struct CxAllocation *next,*previous;
    CxControl *control;
    LONG id,level;
    unsigned char live;
} CxAllocation;

enum { CxNoTracking, CxObjectCount, CxObjectInstances, CxBreakOnErrors };
static SRWLOCK cx_heap_lock=SRWLOCK_INIT;
static CxAllocation *cx_allocations;
static LONG cx_tracking,cx_next_id,cx_live_count,cx_break_alloc,cx_break_free;
static int cx_allocated;

static size_t cx_alignment(size_t requested){
    return requested<MEMORY_ALLOCATION_ALIGNMENT?MEMORY_ALLOCATION_ALIGNMENT:requested;
}

static CxAllocation *cx_allocation(void *p){return ((CxAllocation **)p)[-2];}

static void *cx_storage_try(size_t bytes,size_t alignment,size_t prefix){
    if(alignment && (alignment&(alignment-1)))return NULL;
    alignment=cx_alignment(alignment);
    if(prefix<2*sizeof(void *))prefix=2*sizeof(void *);
    size_t overhead=sizeof(CxAllocation)+prefix;
    if(alignment-1>SIZE_MAX-overhead || bytes>SIZE_MAX-overhead-(alignment-1))return NULL;
    CxAllocation *block=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,bytes+overhead+alignment-1);
    if(!block)return NULL;
    uintptr_t first=(uintptr_t)block+overhead;
    void *object=(void *)((first+alignment-1)&~(uintptr_t)(alignment-1));
    ((CxAllocation **)object)[-2]=block;
    AcquireSRWLockExclusive(&cx_heap_lock);
    cx_allocated=1;
    block->live=1;
    block->level=cx_tracking;
    if(block->level>=CxObjectCount)++cx_live_count;
    if(block->level>=CxObjectInstances){
        block->id=++cx_next_id;
        block->next=cx_allocations;
        if(cx_allocations)cx_allocations->previous=block;
        cx_allocations=block;
    }
    int stop=block->id && block->id==cx_break_alloc;
    ReleaseSRWLockExclusive(&cx_heap_lock);
    if(stop)DebugBreak();
    return object;
}

static void cx_storage_free(void *object){
    if(!object)return;
    CxAllocation *block=cx_allocation(object);
    AcquireSRWLockExclusive(&cx_heap_lock);
    LONG level=block->level;
    int stop=!block->live || (block->id && block->id==cx_break_free);
    if(block->live){
        block->live=0;
        block->control=NULL;
        if(level>=CxObjectCount)--cx_live_count;
        if(level==CxObjectInstances){
            if(block->previous)block->previous->next=block->next;
            else cx_allocations=block->next;
            if(block->next)block->next->previous=block->previous;
        }
    }
    ReleaseSRWLockExclusive(&cx_heap_lock);
    if(stop)DebugBreak();
    if(level!=CxBreakOnErrors)HeapFree(GetProcessHeap(),0,block);
}

static void *cx_allocate_bytes(size_t size,size_t alignment,size_t prefix){
    void *p=cx_storage_try(size,alignment,prefix);
    if(!p)cx_raise(E_OUTOFMEMORY);
    return p;
}

static void cx_track_control(CxControl *control){
    AcquireSRWLockExclusive(&cx_heap_lock);
    cx_allocation(control)->control=control;
    ReleaseSRWLockExclusive(&cx_heap_lock);
}

static void *cx_try_allocate_object(size_t offset,size_t size,size_t alignment,int exception){
    CxControl *control;
    void *object;
    int combined=!exception && size<=16*sizeof(void *);
    if(combined){
        size_t boundary=cx_alignment(alignment);
        if((alignment && (alignment&(alignment-1))) || boundary>SIZE_MAX-sizeof(*control))return NULL;
        size_t padded=(sizeof(*control)+boundary-1)&~(boundary-1);
        if(size>SIZE_MAX-padded)return NULL;
        control=cx_storage_try(padded+size,alignment,0);
        if(!control)return NULL;
        object=(BYTE *)control+padded;
    }else{
        control=cx_storage_try(sizeof(*control),alignment,0);
        if(!control)return NULL;
        object=cx_storage_try(size,alignment,exception?2*sizeof(void *):0);
        if(!object){cx_storage_free(control);return NULL;}
    }
    cx_control_init(control,(IUnknown *)object,(unsigned char)combined,alignment!=0,(unsigned char)exception);
    __builtin_memcpy((BYTE *)object+offset,&control,sizeof(control));
    cx_track_control(control);
    return object;
}

static void *cx_allocate_object(size_t offset,size_t size,size_t alignment,int exception){
    if(offset>size || sizeof(void *)>size-offset)cx_raise(E_INVALIDARG);
    void *object=cx_try_allocate_object(offset,size,alignment,exception);
    if(!object)cx_raise(E_OUTOFMEMORY);
    return object;
}

void *cx_alloc(size_t size){return cx_allocate_bytes(size,0,0);}
void *cx_alloc_weak(size_t offset,size_t size){return cx_allocate_object(offset,size,0,0);}
void *cx_alloc_aligned(size_t size,size_t alignment){return cx_allocate_bytes(size,alignment,0);}
void *cx_alloc_aligned_weak(size_t offset,size_t size,size_t alignment){return cx_allocate_object(offset,size,alignment,0);}
void *cx_alloc_exception(size_t size){return cx_allocate_bytes(size,0,2*sizeof(void *));}
void *cx_alloc_exception_weak(size_t offset,size_t size){return cx_allocate_object(offset,size,0,1);}
void *cx_alloc_aligned_exception(size_t size,size_t alignment){return cx_allocate_bytes(size,alignment,sizeof(void *));}
void *cx_alloc_aligned_exception_weak(size_t offset,size_t size,size_t alignment){return cx_allocate_object(offset,size,alignment,1);}
void cx_free(void *object){cx_storage_free(object);}

LONG cx_heap_level(void){return InterlockedCompareExchange(&cx_tracking,0,0);}
LONG cx_heap_count(void){return InterlockedCompareExchange(&cx_live_count,0,0);}
LONG cx_heap_current_id(void){return InterlockedCompareExchange(&cx_next_id,0,0);}
LONG cx_heap_break_on_alloc(void){return InterlockedCompareExchange(&cx_break_alloc,0,0);}
LONG cx_heap_break_on_free(void){return InterlockedCompareExchange(&cx_break_free,0,0);}
void cx_heap_set_break_alloc(LONG id){InterlockedExchange(&cx_break_alloc,id);}
void cx_heap_set_break_free(LONG id){InterlockedExchange(&cx_break_free,id);}

void cx_heap_set_level(LONG level){
    AcquireSRWLockExclusive(&cx_heap_lock);
    int late=cx_allocated && (level==CxObjectInstances || level==CxBreakOnErrors);
    int invalid=level<CxNoTracking || level>CxBreakOnErrors;
    if(!late && !invalid)cx_tracking=level;
    ReleaseSRWLockExclusive(&cx_heap_lock);
    if(late || invalid)cx_raise(late?E_FAIL:E_INVALIDARG);
}

typedef struct { IUnknown *object; LONG id; } CxTrackedObject;
typedef HRESULT (WINAPI *CxVisit)(IUnknown *,IUnknown *,LONG);

void cx_heap_enumerate(IUnknown *handler){
    if(!handler)cx_raise(E_INVALIDARG);
    AcquireSRWLockShared(&cx_heap_lock);
    size_t count=0,used=0;
    for(CxAllocation *a=cx_allocations;a;a=a->next)if(a->live && a->control)++count;
    CxTrackedObject *items=count<=SIZE_MAX/sizeof(*items) && count?
        HeapAlloc(GetProcessHeap(),0,count*sizeof(*items)):NULL;
    if(count && !items){ReleaseSRWLockShared(&cx_heap_lock);cx_raise(E_OUTOFMEMORY);}
    for(CxAllocation *a=cx_allocations;a;a=a->next){
        CxControl *c=a->control;
        if(!c || !a->live)continue;
        LONG strong=InterlockedCompareExchange(&c->strong,0,0);
        while(strong>0){
            LONG previous=InterlockedCompareExchange(&c->strong,strong+1,strong);
            if(previous==strong){
                if(c->target && c->target->lpVtbl)items[used++]=(CxTrackedObject){c->target,a->id};
                else InterlockedDecrement(&c->strong);
                break;
            }
            strong=previous;
        }
    }
    ReleaseSRWLockShared(&cx_heap_lock);
    HRESULT hr=S_OK;
    for(size_t i=0;i<used;++i){
        if(SUCCEEDED(hr))hr=((CxVisit)(*(void ***)handler)[3])(handler,items[i].object,items[i].id);
        IUnknown_Release(items[i].object);
    }
    if(items)HeapFree(GetProcessHeap(),0,items);
    cx_check(hr);
}
