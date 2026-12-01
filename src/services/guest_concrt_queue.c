/* Concurrency::details::_Concurrent_queue_base_v4、_Concurrent_queue_iterator_base_v4 與 _Concurrent_vector_base_v4（concrt140.dll）的客體常式。
 * 與 ConcRT 相同的演算法：全域 head／tail ticket 以原子指令配號，依 ticket*3 mod 8 分到 8 條微佇列；
 * 每條微佇列以自己的 head／tail 計數排序同佇列的 push／pop，分頁鏈結只在短暫 spin lock 下修改。
 * 元素搬移與分頁配置直接呼叫衍生類別的虛擬函式（客體對客體，不離開 resident AOT、不經宿主協調者）。
 * 映像沒有匯入表；配置、讓出執行與拋出例外的入口由宿主在映射前填入 guest_concrt_host[]。 */
#include "concrt_queue_layout.h"
typedef __SIZE_TYPE__ Size;
typedef __UINTPTR_TYPE__ Pointer;
typedef __UINT32_TYPE__ Word;
#if defined(CONCRT_QUEUE_NATIVE_TEST)
/* 宿主原生單元測試：同一份演算法以原生 ABI 編譯，沒有 SEH 展開表。 */
#define MEMBER
#define CALL
#define EXPORT
#elif defined(__i386__)
#define MEMBER __attribute__((thiscall))
#define CALL __attribute__((stdcall))
#define EXPORT __declspec(dllexport)
#else
#define MEMBER
#define CALL
#define EXPORT __declspec(dllexport)
#endif
#define INLINE static __attribute__((always_inline)) inline
#define QUEUES ((Size)CONCRT_QUEUE_MICRO_QUEUES)

typedef struct Page {struct Page* next;Size mask;} Page;
typedef struct Queue Queue;
typedef void (MEMBER *ItemCall)(Queue*,Pointer,Pointer,Pointer);
typedef Page* (MEMBER *AllocatePage)(Queue*);
typedef void (MEMBER *DeallocatePage)(Queue*,Page*);
typedef struct {Page* head_page;Size head_counter;Page* tail_page;Size tail_counter;Word page_lock;} Micro;
typedef struct {
    Size head_counter;char head_padding[64-sizeof(Size)];
    Size tail_counter;char tail_padding[64-sizeof(Size)];
    Micro array[CONCRT_QUEUE_MICRO_QUEUES];
} Rep;
struct Queue {void* const* vtable;Rep* rep;Size items_per_page,item_size;};
_Static_assert(sizeof(Queue)==4*sizeof(Pointer),"_Concurrent_queue_base_v4 佈局");
_Static_assert(__builtin_offsetof(Queue,rep)==CONCRT_QUEUE_REP*sizeof(Pointer) &&
    __builtin_offsetof(Queue,items_per_page)==CONCRT_QUEUE_ITEMS_PER_PAGE*sizeof(Pointer) &&
    __builtin_offsetof(Queue,item_size)==CONCRT_QUEUE_ITEM_SIZE*sizeof(Pointer),"_Concurrent_queue_base_v4 欄位");
_Static_assert(sizeof(Page)==2*sizeof(Pointer),"_Page 前綴");

/* 初值非零讓陣列留在已初始化資料區；宿主映射前覆寫，之後整個映像唯讀。 */
EXPORT Pointer guest_concrt_host[CONCRT_QUEUE_HOST_COUNT]={1};
#ifndef CONCRT_QUEUE_NATIVE_TEST
/* 識別碼以 32 位元原子操作配號，按實際持有狀態的 DLL 隔離。
 * 每個版本的表在唯讀區，編號各自位於此程序的可寫客體頁。 */
typedef struct {const void* table; Word id;} Identity;
typedef struct {Word object,async;} IdentityCounters;
typedef struct {Word context,scheduler;IdentityCounters owners[4];Pointer timer_queues[4];} ResourceIds;
EXPORT __attribute__((section(".ajids"))) ResourceIds identity_counters={.scheduler=2};
_Static_assert(__builtin_offsetof(ResourceIds,scheduler)==4,"宿主與客體的排程器識別碼欄位");
EXPORT const volatile Word resource_node_count=1;
/* x64 的自旋狀態與讓出函式指標間有對齊填充。 */
typedef struct {Word spins,yields,state;void (*callback)(void);} SpinWaitState;
_Static_assert(__builtin_offsetof(SpinWaitState,callback)==(sizeof(Pointer)==8?16:12),"SpinWait 回呼位置");
EXPORT SpinWaitState* MEMBER spin_wait_assign(SpinWaitState* destination,const SpinWaitState* source){
    destination->spins=source->spins;
    destination->yields=source->yields;
    destination->state=source->state;
    destination->callback=source->callback;
    return destination;
}
EXPORT const volatile unsigned char identity_rtti[CONCRT_IDENTITY_RTTI_BYTES]={0};
EXPORT const volatile Pointer identity_tables[4][2]={{0}};
/* VC10 的解構子非虛擬，第一槽就是 _Fire；VC11 起第一槽為刪除解構子。兩個表各有 RTTI 前綴。 */
EXPORT const volatile Pointer timer_tables[5]={0};

EXPORT Word MEMBER identity_get(const Identity* self){return self->id;}
#define OBJECT_IDENTITY(ver,slot) \
    EXPORT Identity* MEMBER object_id##ver(Identity* self,Word id){ \
        self->table=(const void*)&identity_tables[slot][1];self->id=id;return self; \
    } \
    EXPORT Identity* MEMBER object##ver(Identity* self){ \
        return object_id##ver(self,__atomic_fetch_add(&identity_counters.owners[slot].object,2U,__ATOMIC_RELAXED)); \
    }
#define ASYNC_IDENTITY(ver,slot) \
    EXPORT Word async##ver(void){return __atomic_add_fetch(&identity_counters.owners[slot].async,1U,__ATOMIC_RELAXED);}
OBJECT_IDENTITY(100,0)
OBJECT_IDENTITY(110,1)
OBJECT_IDENTITY(120,2)
OBJECT_IDENTITY(140,3)
ASYNC_IDENTITY(110,1)
ASYNC_IDENTITY(120,2)
ASYNC_IDENTITY(140,3)
#undef ASYNC_IDENTITY
#undef OBJECT_IDENTITY

EXPORT Word resource_context_id(void){
    Word id;
    do {id=__atomic_fetch_add(&identity_counters.context,1U,__ATOMIC_RELAXED);} while(id==~0U);
    return id;
}
EXPORT Word resource_scheduler_id(void){
    Word id;
    do {id=__atomic_fetch_add(&identity_counters.scheduler,1U,__ATOMIC_RELAXED);} while(id<2U || id==~0U);
    return id;
}
EXPORT Word resource_processor_count(void){return *(const volatile Word *)(Pointer)CONCRT_SHARED_PROCESSORS;}
EXPORT Word resource_nodes(void){return resource_node_count;}
INLINE Word os_version(int vc10){
    const Word major=*(const volatile Word *)(Pointer)CONCRT_SHARED_NT_MAJOR;
    const Word minor=*(const volatile Word *)(Pointer)CONCRT_SHARED_NT_MINOR;
    return concrt_resource_os(major,minor,vc10);
}
EXPORT Word resource_os_version(void){return os_version(0);}
EXPORT Word resource_os_version10(void){return os_version(1);}
#endif
typedef void* (*HostAllocate)(Size,Size);
typedef void (*HostFree)(void*);
typedef int (CALL *HostYield)(void);
typedef void (MEMBER *HostThrow)(const Queue*);
typedef void (*HostPurecall)(void);

#define LOAD(p) __atomic_load_n((p),__ATOMIC_ACQUIRE)
#define STORE(p,v) __atomic_store_n((p),(v),__ATOMIC_RELEASE)

/* 短暫自旋後讓出時間片：持有 ticket 的執行緒可能未被排上 vCPU（含單核設定），不可無限佔用處理器。 */
INLINE void backoff(unsigned* spins){
    if(++*spins<32){__asm__ volatile("pause");return;}
    *spins=0;(void)((HostYield)guest_concrt_host[CONCRT_QUEUE_HOST_YIELD])();
}
INLINE void wait_until_equal(const Size* location,Size value){unsigned spins=0;while(LOAD(location)!=value)backoff(&spins);}
INLINE void wait_while_equal(const Size* location,Size value){unsigned spins=0;while(LOAD(location)==value)backoff(&spins);}
INLINE void lock_pages(Micro* queue){unsigned spins=0;while(__atomic_exchange_n(&queue->page_lock,1,__ATOMIC_ACQUIRE))backoff(&spins);}
INLINE void unlock_pages(Micro* queue){STORE(&queue->page_lock,0);}
#ifndef CONCRT_QUEUE_NATIVE_TEST
#include "guest_concrt_private_locks.inc"
#endif

/* ConcRT 的 push／pop finalizer：不論元素建構或指派是否拋出例外，都要推進微佇列計數並釋放用完的分頁，
 * 否則後續同一微佇列的 ticket 會永遠等待。 */
typedef struct {Micro* queue;Size ticket;Page* page;Queue* base;int pop;} Guard;
static __attribute__((noinline)) void finalize(Guard* guard){
    Micro* queue=guard->queue;
    if(!guard->pop){STORE(&queue->tail_counter,guard->ticket);return;}
    Page* page=guard->page;
    if(page){
        lock_pages(queue);
        Page* next=page->next;queue->head_page=next;if(!next)queue->tail_page=0;
        unlock_pages(queue);
    }
    STORE(&queue->head_counter,guard->ticket);
    if(page)((DeallocatePage)guard->base->vtable[CONCRT_QUEUE_SLOT_DEALLOCATE_PAGE])(guard->base,page);
}

#if defined(__x86_64__) && !defined(CONCRT_QUEUE_NATIVE_TEST)
/* x64：經過帶有 unwind handler 的跳板呼叫衍生類別；C++ 例外展開穿越時執行 finalizer（等同 ConcRT 的 RAII 物件）。
 * 跳板框架 56 bytes，guard 存在 establisher frame+32（被呼叫者只有四個暫存器參數，不使用該位置）。 */
typedef struct {Word code,flags;} ExceptionRecord;
__attribute__((used)) int guest_concrt_unwind(ExceptionRecord* record,void* frame,void* context,void* dispatcher){
    (void)context;(void)dispatcher;
    /* EXCEPTION_UNWINDING｜EXIT_UNWIND｜TARGET_UNWIND｜COLLIDED_UNWIND */
    if(record->flags&0x66U)finalize(*(Guard**)((char*)frame+32));
    return 1; /* ExceptionContinueSearch */
}
void guest_concrt_guarded(Guard*,void*,Pointer,Pointer,Pointer,Pointer);
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".globl guest_concrt_guarded\n"
    ".def guest_concrt_guarded; .scl 2; .type 32; .endef\n"
    ".seh_proc guest_concrt_guarded\n"
    "guest_concrt_guarded:\n"
    "    subq $56, %rsp\n"
    "    .seh_stackalloc 56\n"
    "    .seh_endprologue\n"
    "    movq %rcx, 32(%rsp)\n"
    "    movq %rdx, %rax\n"
    "    movq %r8, %rcx\n"
    "    movq %r9, %rdx\n"
    "    movq 96(%rsp), %r8\n"
    "    movq 104(%rsp), %r9\n"
    "    callq *%rax\n"
    "    nop\n"
    "    addq $56, %rsp\n"
    "    retq\n"
    "    .seh_handler guest_concrt_unwind, @unwind\n"
    "    .seh_endproc\n");
INLINE void call_item(Guard* guard,void* target,Queue* self,Pointer a,Pointer b,Pointer c){
    guest_concrt_guarded(guard,target,(Pointer)self,a,b,c);
}
#else
/* Win32 沒有表格式 unwind；例外穿越時不補做 finalizer（與未加例外處理的實作相同，僅正常返回路徑完整）。 */
INLINE void call_item(Guard* guard,void* target,Queue* self,Pointer a,Pointer b,Pointer c){
    (void)guard;((ItemCall)target)(self,a,b,c);
}
#endif

INLINE Micro* choose(Rep* rep,Size ticket){return &rep->array[ticket*CONCRT_QUEUE_PHI%QUEUES];}

static void push(Queue* self,Pointer source,unsigned slot){
    Rep* rep=self->rep;
    Size ticket=__atomic_fetch_add(&rep->tail_counter,1,__ATOMIC_SEQ_CST);
    Micro* queue=choose(rep,ticket);
    ticket&=~(QUEUES-1);
    const Size index=ticket/QUEUES&(self->items_per_page-1);
    Page* page=0;
    if(!index){
        /* 衍生類別的 _Allocate_page 配置失敗時自行呼叫 _Internal_throw_exception。 */
        page=((AllocatePage)self->vtable[CONCRT_QUEUE_SLOT_ALLOCATE_PAGE])(self);
        page->mask=0;page->next=0;
    }
    wait_until_equal(&queue->tail_counter,ticket);
    if(page){
        lock_pages(queue);
        Page* tail=queue->tail_page;
        if(tail)tail->next=page;else queue->head_page=page;
        queue->tail_page=page;
        unlock_pages(queue);
    }else page=queue->tail_page;
    Guard guard={queue,ticket+QUEUES,0,self,0};
    call_item(&guard,self->vtable[slot],self,(Pointer)page,index,source);
    /* 建構成功才標記該格有效；pop 依 mask 決定是否指派並解構。 */
    STORE(&page->mask,page->mask|(Size)1<<index);
    finalize(&guard);
}

static int pop(Micro* queue,void* destination,Size ticket,Queue* self){
    ticket&=~(QUEUES-1);
    wait_until_equal(&queue->head_counter,ticket);
    wait_while_equal(&queue->tail_counter,ticket);
    Page* page=queue->head_page;
    const Size index=ticket/QUEUES&(self->items_per_page-1);
    Guard guard={queue,ticket+QUEUES,index==self->items_per_page-1?page:0,self,1};
    int success=0;
    if(LOAD(&page->mask)>>index&1){
        success=1;
        call_item(&guard,self->vtable[CONCRT_QUEUE_SLOT_ASSIGN_AND_DESTROY],self,(Pointer)destination,(Pointer)page,index);
    }
    finalize(&guard);
    return success;
}

/* 抽象基底的 vtable：建構與解構期間 vptr 指向這裡；純虛擬格轉 _purecall。 */
static void pure_virtual(void){((HostPurecall)guest_concrt_host[CONCRT_QUEUE_HOST_PURECALL])();}
EXPORT void MEMBER guest_concrt_queue_destroy(Queue* self);
static void* MEMBER deleting_destructor(Queue* self,unsigned flags){
    /* 抽象類別不會以基底 vptr 成為完整物件；儲存區由衍生類別的 deleting destructor 釋放。 */
    (void)flags;guest_concrt_queue_destroy(self);return self;
}
static void* const base_vtable[1+6]={0,
    (void*)pure_virtual,(void*)pure_virtual,(void*)pure_virtual,(void*)deleting_destructor,(void*)pure_virtual,(void*)pure_virtual};

EXPORT Queue* MEMBER guest_concrt_queue_construct(Queue* self,Size item_size){
    self->vtable=&base_vtable[1];
    self->items_per_page=item_size<=8?32:item_size<=16?16:item_size<=32?8:item_size<=64?4:item_size<=128?2:1;
    Rep* rep=(Rep*)((HostAllocate)guest_concrt_host[CONCRT_QUEUE_HOST_ALLOCATE])(sizeof(Rep),64);
    if(!rep){
        ((HostThrow)guest_concrt_host[CONCRT_QUEUE_HOST_BAD_ALLOC])(self);
        __builtin_trap();
    }
    volatile Size* words=(volatile Size*)rep;
    for(Size i=0;i<sizeof(Rep)/sizeof(Size);++i)words[i]=0;
    self->rep=rep;self->item_size=item_size;
    return self;
}
EXPORT void MEMBER guest_concrt_queue_destroy(Queue* self){
    self->vtable=&base_vtable[1];
    ((HostFree)guest_concrt_host[CONCRT_QUEUE_HOST_FREE])(self->rep);
}
EXPORT void MEMBER guest_concrt_queue_push(Queue* self,const void* source){push(self,(Pointer)source,CONCRT_QUEUE_SLOT_COPY_ITEM);}
EXPORT void MEMBER guest_concrt_queue_move_push(Queue* self,void* source){push(self,(Pointer)source,CONCRT_QUEUE_SLOT_MOVE_ITEM);}
EXPORT unsigned char MEMBER guest_concrt_queue_pop_if_present(Queue* self,void* destination){
    Rep* rep=self->rep;Size ticket;
    do{
        for(;;){
            ticket=LOAD(&rep->head_counter);
            /* 佇列在觀察當下是空的。 */
            if((__PTRDIFF_TYPE__)(LOAD(&rep->tail_counter)-ticket)<=0)return 0;
            /* 取得 ticket；被其他執行緒搶先就重試。 */
            Size expected=ticket;
            if(__atomic_compare_exchange_n(&rep->head_counter,&expected,ticket+1,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST))break;
        }
        /* 該 ticket 的元素建構曾失敗（mask 未設）時取下一個。 */
    }while(!pop(choose(rep,ticket),destination,ticket,self));
    return 1;
}
EXPORT Size MEMBER guest_concrt_queue_size(const Queue* self){
    const Rep* rep=self->rep;
    return (Size)(__PTRDIFF_TYPE__)(LOAD(&rep->tail_counter)-LOAD(&rep->head_counter));
}
EXPORT unsigned char MEMBER guest_concrt_queue_empty(const Queue* self){
    const Rep* rep=self->rep;
    const Size tail=LOAD(&rep->tail_counter),head=LOAD(&rep->head_counter);
    /* 兩次讀取間 tail 改變，表示其間佇列曾經非空。 */
    return tail==LOAD(&rep->tail_counter) && (__PTRDIFF_TYPE__)(tail-head)<=0;
}
EXPORT void MEMBER guest_concrt_queue_finish_clear(Queue* self){
    Rep* rep=self->rep;
    for(Size i=0;i<QUEUES;++i){
        Micro* queue=&rep->array[i];
        Page* tail=queue->tail_page;
        if(!tail)continue;
        /* 清空後每條微佇列至多留下一頁（尾頁）；交還衍生類別的配置器。 */
        ((DeallocatePage)self->vtable[CONCRT_QUEUE_SLOT_DEALLOCATE_PAGE])(self,tail);
        if(queue->head_page==tail)queue->head_page=0;
        queue->tail_page=0;
    }
}
EXPORT void MEMBER guest_concrt_queue_swap(Queue* self,Queue* other){
    Rep* rep=self->rep;self->rep=other->rep;other->rep=rep;
}

/* ---- _Concurrent_queue_iterator_base_v4：{_My_rep, _My_item}。rep 記錄目前 ticket 與 8 條微佇列的目前頁，
 * 與 ConcRT 相同：ticket 等於佇列 tail 時為結尾（item NULL），元素建構失敗（mask 未設）的格子略過。 */
typedef struct {Size head_counter;const Queue* queue;Page* array[CONCRT_QUEUE_MICRO_QUEUES];} IteratorRep;
typedef struct {IteratorRep* rep;void* item;} Iterator;
_Static_assert(sizeof(Iterator)==2*sizeof(Pointer),"_Concurrent_queue_iterator_base_v4 佈局");
static int iterator_get(IteratorRep* rep,void** item,Size ticket){
    const Queue* queue=rep->queue;
    if(ticket==LOAD(&queue->rep->tail_counter)){*item=0;return 1;}
    Page* page=rep->array[ticket*CONCRT_QUEUE_PHI%QUEUES];
    const Size index=ticket/QUEUES&(queue->items_per_page-1);
    *item=(unsigned char*)(page+1)+queue->item_size*index;
    return (LOAD(&page->mask)>>index&1)!=0;
}
static IteratorRep* iterator_rep_allocate(const Queue* owner){
    IteratorRep* rep=(IteratorRep*)((HostAllocate)guest_concrt_host[CONCRT_QUEUE_HOST_ALLOCATE])(sizeof(IteratorRep),sizeof(Pointer));
    if(!rep){((HostThrow)guest_concrt_host[CONCRT_QUEUE_HOST_BAD_ALLOC])(owner);__builtin_trap();}
    return rep;
}
EXPORT void MEMBER guest_concrt_iterator_advance(Iterator* self);
EXPORT Iterator* MEMBER guest_concrt_iterator_construct(Iterator* self,const Queue* queue){
    IteratorRep* rep=iterator_rep_allocate(queue);
    rep->head_counter=LOAD(&queue->rep->head_counter);rep->queue=queue;
    for(Size i=0;i<QUEUES;++i)rep->array[i]=queue->rep->array[i].head_page;
    self->rep=rep;self->item=0;
    if(!iterator_get(rep,&self->item,rep->head_counter))guest_concrt_iterator_advance(self);
    return self;
}
EXPORT void MEMBER guest_concrt_iterator_assign(Iterator* self,const Iterator* other){
    if(self->rep!=other->rep){
        if(self->rep){((HostFree)guest_concrt_host[CONCRT_QUEUE_HOST_FREE])(self->rep);self->rep=0;}
        if(other->rep){IteratorRep* rep=iterator_rep_allocate(other->rep->queue);*rep=*other->rep;self->rep=rep;}
    }
    self->item=other->item;
}
EXPORT void MEMBER guest_concrt_iterator_advance(Iterator* self){
    IteratorRep* rep=self->rep;
    for(;;){
        Size ticket=rep->head_counter;const Queue* queue=rep->queue;
        /* 離開頁面最後一格時，該微佇列改指下一頁。 */
        if((ticket/QUEUES&(queue->items_per_page-1))==queue->items_per_page-1){Page** root=&rep->array[ticket*CONCRT_QUEUE_PHI%QUEUES];*root=(*root)->next;}
        rep->head_counter=++ticket;
        if(iterator_get(rep,&self->item,ticket))return;
    }
}
EXPORT void MEMBER guest_concrt_iterator_destroy(Iterator* self){
    if(self->rep)((HostFree)guest_concrt_host[CONCRT_QUEUE_HOST_FREE])(self->rep);
    self->rep=0;
}

/* ---- _Concurrent_vector_base_v4（TBB 2.x 演算法）：push_back 以原子遞增 _My_early_size 取得索引，分段首格的取得者配置分段，
 * 其他執行緒等待分段發布；_My_first_block 個分段共用一次配置；超過內嵌 3 格時改用 64 格長分段表（以 CAS 發布）。
 * 配置失敗的分段以 _BAD_ALLOC_MARKER（63）標記。配置由衍生類別的 _My_vector_allocator_ptr 提供（元素數）。 */
typedef struct {void* array;} Segment;
typedef struct Vector Vector;
typedef void* (*VectorAllocate)(Vector*,Size);
typedef void (*VectorArrayOp)(void*,Size);
struct Vector {VectorAllocate allocate;Segment storage[CONCRT_VECTOR_SHORT_TABLE];Size first_block;Size early_size;Segment* segment;};
_Static_assert(sizeof(Vector)==CONCRT_VECTOR_WORDS*sizeof(Pointer),"_Concurrent_vector_base_v4 佈局");
/* 不能只驗證總長度：衍生類別會直接初始化與存取這些欄位。 */
_Static_assert(__builtin_offsetof(Vector,storage)==sizeof(Pointer) &&
    __builtin_offsetof(Vector,first_block)==4*sizeof(Pointer) &&
    __builtin_offsetof(Vector,early_size)==5*sizeof(Pointer) &&
    __builtin_offsetof(Vector,segment)==6*sizeof(Pointer),"ConcRT vector 欄位偏移");
#define VECTOR_LONG_TABLE (sizeof(Size)*8)
#define BAD_ALLOC_MARKER ((Pointer)63)
typedef void (*HostLengthError)(const char*);
typedef void (*HostBadAlloc)(void);
static __attribute__((noreturn)) void concrt_bad_alloc(void){((HostBadAlloc)guest_concrt_host[CONCRT_QUEUE_HOST_XBAD_ALLOC])();__builtin_trap();}
#ifndef CONCRT_QUEUE_NATIVE_TEST
EXPORT Size *current_inline_depth(void){
    unsigned char *teb;
#if defined(__i386__)
    __asm__("movl %%fs:0x18,%0":"=r"(teb));
    Size **cached=(Size **)(teb+CONCRT_TEB32_CONTEXT);
#else
    __asm__("movq %%gs:0x30,%0":"=r"(teb));
    Size **cached=(Size **)(teb+CONCRT_TEB64_CONTEXT);
#endif
    Size *context=*cached;
    if(!context){
        typedef Size *(*CurrentContext)(void);
        context=((CurrentContext)guest_concrt_host[CONCRT_HOST_CURRENT_CONTEXT])();
        if(!context)concrt_bad_alloc();
        *cached=context;
    }
    return context+CONCRT_CONTEXT_DEPTH_SLOT;
}

typedef struct Timer Timer;
typedef void (MEMBER *TimerFire)(Timer*);
struct Timer {const volatile Pointer* table;Pointer handle;Word duration;unsigned char repeating;};
_Static_assert(__builtin_offsetof(Timer,handle)==sizeof(Pointer) && __builtin_offsetof(Timer,repeating)==2*sizeof(Pointer)+4,"_Timer 物件欄位");
typedef void (CALL *TimerCallback)(Pointer,Timer*,Pointer);
typedef Pointer (CALL *CreatePoolTimer)(TimerCallback,Timer*,void*);
typedef void (CALL *SetPoolTimer)(Pointer,const long long*,Word,Word);
typedef void (CALL *WaitPoolTimer)(Pointer,int);
typedef void (CALL *ClosePoolTimer)(Pointer);
static Pointer shared_timer_queue(unsigned index){
    Pointer* slot=&identity_counters.timer_queues[index];
    Pointer current=__atomic_load_n(slot,__ATOMIC_ACQUIRE);
    if(current)return current;
    typedef Pointer (CALL *CreateQueue)(void);
    typedef int (CALL *DeleteQueue)(Pointer,Pointer);
    const Pointer created=((CreateQueue)guest_concrt_host[CONCRT_HOST_CREATE_TIMER_QUEUE])();
    if(!created)concrt_bad_alloc();
    if(__atomic_compare_exchange_n(slot,&current,created,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return created;
    ((DeleteQueue)guest_concrt_host[CONCRT_HOST_DELETE_TIMER_QUEUE])(created,~(Pointer)0);
    return current;
}
EXPORT Pointer timer_queue100(void){return shared_timer_queue(0);}
EXPORT Pointer timer_queue110(void){return shared_timer_queue(1);}
EXPORT Pointer timer_queue120(void){return shared_timer_queue(2);}
EXPORT Pointer timer_queue140(void){return shared_timer_queue(3);}
static Timer* init_timer(Timer* self,Word duration,unsigned char repeating,const volatile Pointer* table){
    self->table=table;self->handle=0;self->duration=duration;self->repeating=repeating!=0;return self;
}
EXPORT Timer* MEMBER timer_construct10(Timer* self,Word duration,unsigned char repeating){return init_timer(self,duration,repeating,timer_tables+1);}
EXPORT Timer* MEMBER timer_construct(Timer* self,Word duration,unsigned char repeating){return init_timer(self,duration,repeating,timer_tables+3);}
static void CALL fire_timer10(Pointer instance,Timer* self,Pointer timer){
    (void)instance;(void)timer;((TimerFire)self->table[0])(self);
}
static void CALL fire_timer(Pointer instance,Timer* self,Pointer timer){
    (void)instance;(void)timer;((TimerFire)self->table[1])(self);
}
static void arm_timer(Timer* self,TimerCallback fire){
    if(self->handle)return;
    const Pointer timer=((CreatePoolTimer)guest_concrt_host[CONCRT_HOST_CREATE_TP_TIMER])(fire,self,(void*)0);
    if(!timer)concrt_bad_alloc();
    const long long due=-(long long)self->duration*10000;
    self->handle=timer;
    ((SetPoolTimer)guest_concrt_host[CONCRT_HOST_SET_TP_TIMER])(timer,&due,self->repeating?self->duration:0,0);
}
EXPORT void MEMBER timer_start10(Timer* self){arm_timer(self,fire_timer10);}
EXPORT void MEMBER timer_start(Timer* self){arm_timer(self,fire_timer);}
EXPORT void MEMBER timer_stop(Timer* self){
    const Pointer timer=self->handle;
    if(!timer)return;
    ((SetPoolTimer)guest_concrt_host[CONCRT_HOST_SET_TP_TIMER])(timer,(void*)0,0,0);
    ((WaitPoolTimer)guest_concrt_host[CONCRT_HOST_WAIT_TP_TIMER])(timer,1);
    ((ClosePoolTimer)guest_concrt_host[CONCRT_HOST_CLOSE_TP_TIMER])(timer);
    self->handle=0;
}
EXPORT void MEMBER timer_destruct10(Timer* self){timer_stop(self);self->table=timer_tables+1;}
EXPORT void MEMBER timer_destruct(Timer* self){timer_stop(self);self->table=timer_tables+3;}
EXPORT Timer* MEMBER timer_delete(Timer* self,Word flags){
    void* allocation=self;
    if(flags&2U){
        Size* prefix=(Size*)self-1;allocation=prefix;
        for(Size i=*prefix;i;--i)timer_destruct(self+i-1);
    }else timer_destruct(self);
    if(flags&1U)((HostFree)guest_concrt_host[CONCRT_QUEUE_HOST_RAW_FREE])(allocation);
    return self;
}
#endif
/* ConcRT 的 false-sharing 配置邊界是 64 bytes。回傳指標前一格保存真正的 CRT 配置位址。 */
enum { NFS_LINE_SIZE=64 };
EXPORT Size capture_callstack(void** frames,Size skip,Size capacity){
    typedef unsigned short (CALL *Capture)(Word,Word,void**,Word*);
#if defined(__i386__)
    // Win32 展開器沿 EBP 鏈回溯，包裝函式也必須提供自己的框架。
    __asm__ volatile("" :: "r"(__builtin_frame_address(0)));
#endif
    return ((Capture)guest_concrt_host[CONCRT_QUEUE_HOST_CAPTURE_STACK])((Word)skip+1U,(Word)capacity,frames,0);
}
EXPORT Size combinable_size(void){
    typedef unsigned (*Processors)(void);
    const unsigned processors=((Processors)guest_concrt_host[CONCRT_QUEUE_HOST_PROCESSORS])();
    // 公開排程查詢不會隱含附加排程器。候選桶數要大於虛擬處理器數的兩倍。
    static const unsigned short buckets[]={11,19,37,67,73,151,281};
    if(processors==(unsigned)-1)return buckets[0];
    for(unsigned i=0;i<sizeof(buckets)/sizeof(*buckets);++i)
        if(processors<=buckets[i]/2U)return buckets[i];
    return buckets[sizeof(buckets)/sizeof(*buckets)-1];
}
EXPORT Size nfs_line_size(void){return NFS_LINE_SIZE;}
EXPORT void* nfs_allocate(Size count,Size width,void* hint){
    (void)hint;
    Size bytes;
    if((count && !width) || __builtin_mul_overflow(count,width,&bytes) || bytes>(Size)-1-NFS_LINE_SIZE)
        concrt_bad_alloc();
    typedef void* (*Malloc)(Size);
    void* base=((Malloc)guest_concrt_host[CONCRT_QUEUE_HOST_MALLOC])(bytes+NFS_LINE_SIZE);
    if(!base)concrt_bad_alloc();
    Pointer aligned=((Pointer)base+NFS_LINE_SIZE)&~(Pointer)(NFS_LINE_SIZE-1);
    ((void**)aligned)[-1]=base;
    return (void*)aligned;
}
EXPORT void nfs_free(void* ptr){
    if(ptr)((HostFree)guest_concrt_host[CONCRT_QUEUE_HOST_RAW_FREE])(((void**)ptr)[-1]);
}
INLINE Size segment_index_of(Size index){index|=1;return (Size)(sizeof(Size)*8-1)-(Size)(sizeof(Size)==8?__builtin_clzll((unsigned long long)index):__builtin_clz((unsigned)index));}
#ifndef CONCRT_QUEUE_NATIVE_TEST
EXPORT Word resource_log2(Size value){return (Word)segment_index_of(value);}
#endif
INLINE Size segment_base(Size k){return ((Size)1<<k)&~(Size)1;}
INLINE Size segment_size(Size k){return (Size)1<<k;}
#include "guest_concrt_vector.inc"
