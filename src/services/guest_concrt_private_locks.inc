/* 兩類鎖的欄位均為兩個 32 位整數，標頭的內嵌成員會直接檢查它們。 */
typedef struct {Word state,writers;} PrivateRwLock;
typedef struct {Word depth,owner;} PrivateReentrantLock;
_Static_assert(sizeof(PrivateRwLock)==8 && sizeof(PrivateReentrantLock)==8,"ConcRT lock ABI");

INLINE Word private_thread_id(void){
    Word id;
#if defined(__i386__)
    __asm__("movl %%fs:0x24,%0":"=r"(id));
#else
    __asm__("movl %%gs:0x48,%0":"=r"(id));
#endif
    return id;
}

EXPORT PrivateRwLock* MEMBER private_rw_init(PrivateRwLock* lock){
    lock->state=0;
    lock->writers=0;
    return lock;
}
EXPORT void MEMBER private_rw_read(PrivateRwLock* lock){
    unsigned spins=0;
    for(;;){
        Word readers=LOAD(&lock->state);
        if(!LOAD(&lock->writers) && readers<0x7fffffffU &&
           __atomic_compare_exchange_n(&lock->state,&readers,readers+1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return;
        backoff(&spins);
    }
}
EXPORT void MEMBER private_rw_read_release(PrivateRwLock* lock){
    __atomic_fetch_sub(&lock->state,1,__ATOMIC_RELEASE);
}
INLINE int private_take_write(PrivateRwLock* lock){
    Word free_state=0;
    return __atomic_compare_exchange_n(&lock->state,&free_state,~0U,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED);
}
EXPORT void MEMBER private_rw_write(PrivateRwLock* lock){
    unsigned spins=0;
    __atomic_add_fetch(&lock->writers,1,__ATOMIC_ACQ_REL);
    while(!private_take_write(lock))backoff(&spins);
}
EXPORT int MEMBER private_rw_try_write(PrivateRwLock* lock){
    if(!private_take_write(lock))return 0;
    __atomic_add_fetch(&lock->writers,1,__ATOMIC_ACQ_REL);
    return 1;
}
EXPORT void MEMBER private_rw_write_release(PrivateRwLock* lock){
    STORE(&lock->state,0);
    __atomic_sub_fetch(&lock->writers,1,__ATOMIC_RELEASE);
}

EXPORT PrivateReentrantLock* MEMBER private_reentrant_init(PrivateReentrantLock* lock){
    lock->depth=0;
    lock->owner=~0U;
    return lock;
}
INLINE int private_take_recursive(PrivateReentrantLock* lock,Word thread){
    Word expected=~0U;
    if(!__atomic_compare_exchange_n(&lock->owner,&expected,thread,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED) &&
       expected!=thread)return 0;
    ++lock->depth;
    return 1;
}
EXPORT int MEMBER private_reentrant_try(PrivateReentrantLock* lock){
    return private_take_recursive(lock,private_thread_id());
}
EXPORT void MEMBER private_reentrant_acquire(PrivateReentrantLock* lock){
    const Word thread=private_thread_id();
    unsigned spins=0;
    while(!private_take_recursive(lock,thread))backoff(&spins);
}
EXPORT void MEMBER private_reentrant_release(PrivateReentrantLock* lock){
    if(LOAD(&lock->owner)!=private_thread_id() || !lock->depth)return;
    if(--lock->depth==0)STORE(&lock->owner,~0U);
}

/* _SpinLock 的單一欄位參照呼叫端的 LONG。非零旗標由原擁有者釋放，
 * 等待者不可覆寫它。競爭時沿用共用的讓出機制，單核心也可喚回擁有者。 */
typedef struct {volatile Word* flag;} PrivateSpinLock;
EXPORT PrivateSpinLock* MEMBER private_spin_acquire(PrivateSpinLock* self,volatile Word* flag){
    self->flag=flag;
    unsigned spins=0;
    for(;;){
        Word expected=0;
        if(__atomic_compare_exchange_n(flag,&expected,1,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST))return self;
        do{backoff(&spins);}while(LOAD(flag));
    }
}
EXPORT void MEMBER private_spin_release(PrivateSpinLock* self){
    (void)__atomic_exchange_n(self->flag,0,__ATOMIC_SEQ_CST);
}

/* _Context 包裝借用的 Context 指標。建構時不解參照或附加到排程器。 */
EXPORT Pointer* MEMBER private_context_init(Pointer* self,Pointer context){
    *self=context;
    return self;
}
EXPORT Pointer* MEMBER private_context_default(Pointer* self){
    return private_context_init(self,0);
}
