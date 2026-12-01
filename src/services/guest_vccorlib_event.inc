/* 編譯器在取得清單前會持有第一把 SRW lock。每份快照保留自己的訂閱引用。 */
typedef struct { SRWLOCK publication,writers; } CxEventLock;
typedef struct {
    volatile LONG refs;
    CxApartmentReference delegate;
} CxSubscription;
typedef struct {
    void **vtable;
    volatile LONG refs;
    UINT count;
    CxSubscription *items[];
} CxEventArray;

static void cx_subscription_release(CxSubscription *subscription){
    if(InterlockedDecrement(&subscription->refs))return;
    cx_drop_reference(&subscription->delegate,FALSE);
    HeapFree(GetProcessHeap(),0,subscription);
}

static CxSubscription *cx_subscribe(IUnknown *delegate){
    if(!delegate)cx_raise(E_INVALIDARG);
    CxSubscription *item=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*item));
    if(!item)cx_raise(E_OUTOFMEMORY);
    item->refs=1;
    HRESULT hr=cx_capture(&item->delegate,delegate);
    if(FAILED(hr)){cx_subscription_release(item);cx_raise(hr);}
    return item;
}

static ULONG WINAPI cx_array_addref(CxEventArray *array){return InterlockedIncrement(&array->refs);}

static ULONG WINAPI cx_array_release(CxEventArray *array){
    ULONG remaining=InterlockedDecrement(&array->refs);
    if(!remaining){
        for(UINT i=0;i<array->count;++i)cx_subscription_release(array->items[i]);
        HeapFree(GetProcessHeap(),0,array);
    }
    return remaining;
}

static HRESULT WINAPI cx_array_query(CxEventArray *array,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!cx_guid_is(iid,&cx_unknown) && !cx_guid_is(iid,&cx_inspectable) && !cx_guid_is(iid,&cx_agile))return E_NOINTERFACE;
    cx_array_addref(array);*out=array;return S_OK;
}
static HRESULT WINAPI cx_array_class(CxEventArray *array,HSTRING *out){
    (void)array;
    if(!out)return E_POINTER;
    *out=NULL;return E_NOTIMPL; /* 私有快照沒有可啟用的 WinRT 類別名稱。 */
}
static void *cx_array_vtable[]={cx_array_query,cx_array_addref,cx_array_release,cx_ex_iids,cx_array_class,cx_ex_trust};

static CxEventArray *cx_array_create(UINT n){
    size_t bytes;
    if(__builtin_mul_overflow((size_t)n,sizeof(CxSubscription *),&bytes) ||
       __builtin_add_overflow(bytes,sizeof(CxEventArray),&bytes))return NULL;
    CxEventArray *array=HeapAlloc(GetProcessHeap(),0,bytes);
    if(array){array->vtable=cx_array_vtable;array->refs=1;array->count=0;}
    return array;
}

static void cx_copy_subscription(CxEventArray *dest,CxSubscription *item){
    InterlockedIncrement(&item->refs);
    dest->items[dest->count++]=item;
}

void WINAPI cx_event_init(CxEventArray **field){*field=NULL;}
void WINAPI cx_event_uninit(CxEventArray **field){
    CxEventArray *old=InterlockedExchangePointer((void *volatile *)field,NULL);
    if(old)cx_array_release(old);
}

CxEventArray *WINAPI cx_event_snapshot(CxEventArray *array,CxEventLock *lock){
    AcquireSRWLockShared(&lock->publication);
    if(array)cx_array_addref(array);
    ReleaseSRWLockShared(&lock->publication);
    return array;
}
UINT WINAPI cx_event_size(CxEventArray *array){return array->count;}

IUnknown *WINAPI cx_event_at(CxEventArray *array,UINT index,REFIID iid,int64_t *token){
    if(index>=array->count)cx_raise(E_BOUNDS);
    CxSubscription *item=array->items[index];
    *token=(int64_t)(uintptr_t)item;
    IUnknown *out=NULL;
    HRESULT hr=cx_reference_query(&item->delegate,iid,(void **)&out);
    cx_check(hr);
    return out;
}

static void cx_publish_events(CxEventArray **field,CxEventLock *lock,CxEventArray *updated){
    CxEventArray *previous=*field;
    AcquireSRWLockExclusive(&lock->publication);
    *field=updated;
    ReleaseSRWLockExclusive(&lock->publication);
    ReleaseSRWLockExclusive(&lock->writers);
    if(previous)cx_array_release(previous);
}

int64_t WINAPI cx_event_add(CxEventArray **field,CxEventLock *lock,IUnknown *delegate){
    CxSubscription *item=cx_subscribe(delegate);
    int64_t token=(int64_t)(uintptr_t)item;
    AcquireSRWLockExclusive(&lock->writers);
    CxEventArray *previous=*field;
    UINT count=previous?previous->count:0;
    CxEventArray *updated=count<UINT_MAX?cx_array_create(count+1):NULL;
    if(!updated){
        ReleaseSRWLockExclusive(&lock->writers);
        cx_subscription_release(item);cx_raise(E_OUTOFMEMORY);
    }
    for(UINT i=0;i<count;++i)cx_copy_subscription(updated,previous->items[i]);
    updated->items[updated->count++]=item;
    cx_publish_events(field,lock,updated);
    return token;
}

void WINAPI cx_event_remove(CxEventArray **field,CxEventLock *lock,int64_t token){
    AcquireSRWLockExclusive(&lock->writers);
    CxEventArray *previous=*field;
    UINT count=previous?previous->count:0,index=0;
    while(index<count && (int64_t)(uintptr_t)previous->items[index]!=token)++index;
    if(index==count){ReleaseSRWLockExclusive(&lock->writers);return;}
    CxEventArray *updated=NULL;
    if(count>1){
        updated=cx_array_create(count-1);
        if(!updated){ReleaseSRWLockExclusive(&lock->writers);cx_raise(E_OUTOFMEMORY);}
        for(UINT i=0;i<count;++i)if(i!=index)cx_copy_subscription(updated,previous->items[i]);
    }
    cx_publish_events(field,lock,updated);
}
