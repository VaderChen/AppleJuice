/* 每個 WinRT 公寓保有自己的工廠表。鎖只保護索引與內部引用；
   QI、封送、註冊及 Release 均可重入客體程式。 */
typedef struct CxFactoryEntry {
    struct CxFactoryEntry *next;
    volatile LONG refs;
    BOOL remote;
    UINT length;
    CxApartmentReference reference;
    WCHAR name[];
} CxFactoryEntry;

typedef struct CxFactoryCache {
    CxShutdown shutdown;
    UINT64 id;
    APARTMENT_SHUTDOWN_REGISTRATION_COOKIE cookie;
    BOOL retired;
    CxFactoryEntry *entries;
    struct CxFactoryCache *next;
} CxFactoryCache;

static SRWLOCK cx_factory_lock;
static CxFactoryCache *cx_factory_caches;
static ULONG64 cx_factory_generation;
static volatile LONG cx_cache_enabled;
static const GUID cx_multi_query={0x20,0,0,{0xc0,0,0,0,0,0,0,0x46}};

static void cx_drop_factory(CxFactoryEntry *entry,BOOL in_origin){
    if(InterlockedDecrement(&entry->refs))return;
    cx_drop_reference(&entry->reference,in_origin);
    HeapFree(GetProcessHeap(),0,entry);
}

static void cx_drain_factories(CxFactoryCache *cache,BOOL in_origin){
    AcquireSRWLockExclusive(&cx_factory_lock);
    CxFactoryEntry *entry=cache->entries;
    cache->entries=NULL;
    ReleaseSRWLockExclusive(&cx_factory_lock);
    while(entry){
        CxFactoryEntry *next=entry->next;
        cx_drop_factory(entry,in_origin);
        entry=next;
    }
}

static void cx_cache_shutdown(CxShutdown *self,UINT64 id){
    CxFactoryCache *cache=(CxFactoryCache *)self;
    if(cache->id!=id)return;
    AcquireSRWLockExclusive(&cx_factory_lock);
    CxFactoryCache **link=&cx_factory_caches;
    while(*link && *link!=cache)link=&(*link)->next;
    BOOL listed=*link!=NULL;
    if(listed)*link=cache->next;
    cache->retired=TRUE;
    ReleaseSRWLockExclusive(&cx_factory_lock);
    cx_drain_factories(cache,TRUE);
    if(listed)cx_shutdown_release(&self->iface);
}

static CxFactoryCache *cx_find_cache(UINT64 id){
    for(CxFactoryCache *cache=cx_factory_caches;cache;cache=cache->next)
        if(cache->id==id){cx_shutdown_add(&cache->shutdown.iface);return cache;}
    return NULL;
}

static CxFactoryCache *cx_apartment_cache(void){
    UINT64 id;
    if(FAILED(RoGetApartmentIdentifier(&id)))return NULL;
    AcquireSRWLockShared(&cx_factory_lock);
    ULONG64 generation=cx_factory_generation;
    CxFactoryCache *cache=cx_find_cache(id);
    ReleaseSRWLockShared(&cx_factory_lock);
    if(cache)return cache;
    CxFactoryCache *fresh=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*fresh));
    if(!fresh)return NULL;
    cx_shutdown_init(&fresh->shutdown,cx_cache_shutdown,NULL);
    fresh->id=id;
    UINT64 registered;
    if(SUCCEEDED(RoRegisterForApartmentShutdown(&fresh->shutdown.iface,&registered,&fresh->cookie))){
        AcquireSRWLockExclusive(&cx_factory_lock);
        if(registered==id && !fresh->retired && cx_cache_enabled && generation==cx_factory_generation){
            cache=cx_find_cache(id);
            if(!cache){
                fresh->next=cx_factory_caches;
                cx_factory_caches=cache=fresh;
                cx_shutdown_add(&fresh->shutdown.iface);
            }
        }
        ReleaseSRWLockExclusive(&cx_factory_lock);
        if(cache==fresh)return fresh; /* 初始引用交給查詢者，表與關閉通知各持一份。 */
        RoUnregisterForApartmentShutdown(fresh->cookie);
    }
    cx_shutdown_release(&fresh->shutdown.iface);
    return cache;
}

static CxFactoryEntry *cx_find_factory(CxFactoryCache *cache,const WCHAR *name,UINT length){
    for(CxFactoryEntry *entry=cache->entries;entry;entry=entry->next){
        if(entry->length!=length)continue;
        UINT i=0;
        while(i<length && entry->name[i]==name[i])++i;
        if(i==length)return entry;
    }
    return NULL;
}

static void cx_store_factory(CxFactoryCache *cache,const WCHAR *name,UINT length,IUnknown *factory){
    size_t bytes;
    if(__builtin_mul_overflow((size_t)length,sizeof(WCHAR),&bytes) ||
       __builtin_add_overflow(bytes,sizeof(CxFactoryEntry),&bytes))return;
    CxFactoryEntry *entry=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,bytes);
    if(!entry)return;
    entry->refs=1;entry->length=length;
    for(UINT i=0;i<length;++i)entry->name[i]=name[i];
    IUnknown *proxy=NULL;
    entry->remote=SUCCEEDED(IUnknown_QueryInterface(factory,&cx_multi_query,(void **)&proxy));
    if(entry->remote)IUnknown_Release(proxy);
    else if(FAILED(cx_capture(&entry->reference,factory))){cx_drop_factory(entry,TRUE);return;}
    AcquireSRWLockExclusive(&cx_factory_lock);
    BOOL insert=!cache->retired && !cx_find_factory(cache,name,length);
    if(insert){entry->next=cache->entries;cache->entries=entry;}
    ReleaseSRWLockExclusive(&cx_factory_lock);
    if(!insert)cx_drop_factory(entry,TRUE);
}

void __cdecl cx_enable_cache(void){InterlockedExchange(&cx_cache_enabled,1);}

void WINAPI cx_flush_cache(void){
    AcquireSRWLockExclusive(&cx_factory_lock);
    ++cx_factory_generation;
    CxFactoryCache *caches=cx_factory_caches;
    cx_factory_caches=NULL;
    for(CxFactoryCache *c=caches;c;c=c->next)c->retired=TRUE;
    ReleaseSRWLockExclusive(&cx_factory_lock);
    while(caches){
        CxFactoryCache *next=caches->next;
        cx_drain_factories(caches,FALSE);
        RoUnregisterForApartmentShutdown(caches->cookie);
        cx_shutdown_release(&caches->shutdown.iface);
        caches=next;
    }
}

HRESULT __cdecl cx_initialize_data(int model){
    if(model){
        HRESULT hr=RoInitialize(model==1?RO_INIT_SINGLETHREADED:RO_INIT_MULTITHREADED);
        if(FAILED(hr))return hr;
        cx_enable_cache();
    }
    return S_OK;
}
void __cdecl cx_uninitialize_data(int model){
    if(model){InterlockedExchange(&cx_cache_enabled,0);RoUninitialize();}
}

HRESULT WINAPI cx_activation_string(HSTRING id,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_POINTER;
    IUnknown *factory=NULL;
    HRESULT hr=RoGetActivationFactory(id,&cx_activation_factory,(void **)&factory);
    if(SUCCEEDED(hr)){
        hr=IUnknown_QueryInterface(factory,iid,out);
        IUnknown_Release(factory);
    }
    return hr;
}

HRESULT WINAPI cx_activation_name(const WCHAR *name,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!name || !iid)return E_POINTER;
    UINT length=0;
    while(name[length]){if(length==UINT_MAX)return E_INVALIDARG;++length;}
    CxFactoryCache *cache=InterlockedCompareExchange(&cx_cache_enabled,0,0)?cx_apartment_cache():NULL;
    if(cache){
        AcquireSRWLockShared(&cx_factory_lock);
        CxFactoryEntry *entry=cx_find_factory(cache,name,length);
        if(entry)InterlockedIncrement(&entry->refs);
        ReleaseSRWLockShared(&cx_factory_lock);
        if(entry){
            BOOL remote=entry->remote;
            HRESULT hr=remote?E_NOINTERFACE:cx_reference_query(&entry->reference,iid,out);
            cx_drop_factory(entry,TRUE);
            if(SUCCEEDED(hr)){cx_shutdown_release(&cache->shutdown.iface);return hr;}
            if(remote){cx_shutdown_release(&cache->shutdown.iface);cache=NULL;}
        }
    }
    HSTRING_HEADER header;
    HSTRING id=NULL;
    HRESULT hr=WindowsCreateStringReference(name,length,&header,&id);
    if(SUCCEEDED(hr)){
        if(!cache)hr=cx_activation_string(id,iid,out);
        else{
            IUnknown *factory=NULL;
            hr=cx_activation_string(id,&cx_unknown,(void **)&factory);
            if(SUCCEEDED(hr)){
                cx_store_factory(cache,name,length,factory);
                hr=IUnknown_QueryInterface(factory,iid,out);
                IUnknown_Release(factory);
            }
        }
        WindowsDeleteString(id);
    }
    if(cache)cx_shutdown_release(&cache->shutdown.iface);
    return hr;
}
