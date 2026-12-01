/* WRL 把 COM 與 WinRT 的 CreatorMap 指標置於三個連結器界標之間。
   呼叫者提供各段及快取鎖，vccorlib 只維護自己建立的註冊與引用。 */
typedef struct CxCreator CxCreator;
typedef struct CxWrlModule CxWrlModule;
typedef struct {
    void *encoded_factory;
    union { RO_REGISTRATION_COOKIE winrt; DWORD com; } cookie;
} CxWrlFactoryCache;
struct CxCreator {
    HRESULT (WINAPI *create)(UINT *,const CxCreator *,REFIID,IUnknown **);
    union { const GUID *clsid; const WCHAR *(WINAPI *name)(void); } key;
    TrustLevel (WINAPI *trust)(void);
    CxWrlFactoryCache *cache;
    const WCHAR *server;
};
typedef const CxCreator *const *CxEntries;
typedef void (WINAPI *CxUnregister)(void);
__declspec(dllimport) BOOL WINAPI RoOriginateErrorW(HRESULT,UINT,PCWSTR);
typedef struct {
    void *(__thiscall *destroy)(CxWrlModule *,UINT);
    ULONG (WINAPI *increment)(CxWrlModule *);
    ULONG (WINAPI *decrement)(CxWrlModule *);
    ULONG (WINAPI *count)(CxWrlModule *);
    CxEntries (WINAPI *first)(CxWrlModule *);
    CxEntries (WINAPI *middle)(CxWrlModule *);
    CxEntries (WINAPI *last)(CxWrlModule *);
    SRWLOCK *(WINAPI *lock)(CxWrlModule *);
    HRESULT (WINAPI *register_winrt)(CxWrlModule *,const WCHAR *,const WCHAR **,RO_REGISTRATION_COOKIE *,UINT);
    HRESULT (WINAPI *revoke_winrt)(CxWrlModule *,const WCHAR *,RO_REGISTRATION_COOKIE);
    HRESULT (WINAPI *register_com)(CxWrlModule *,const WCHAR *,GUID *,IClassFactory **,DWORD *,UINT);
    HRESULT (WINAPI *revoke_com)(CxWrlModule *,const WCHAR *,DWORD *,UINT);
} CxWrlMethods;
struct CxWrlModule { const CxWrlMethods *vtable; };

static BOOL cx_wrl_name_equal(const WCHAR *a,const WCHAR *b){
    if(!a || !b)return a==b;
    while(*a && *a==*b){++a;++b;}
    return *a==*b;
}

static BOOL cx_wrl_selected(const CxCreator *entry,const WCHAR *server){
    return entry && (!server || cx_wrl_name_equal(entry->server,server));
}

static HRESULT cx_wrl_activate(CxWrlModule *module,const WCHAR *server,HSTRING id,UINT flags,IActivationFactory **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!module)return E_POINTER;
    BOOL embedded=FALSE;
    if(WindowsIsStringEmpty(id) || FAILED(WindowsStringHasEmbeddedNull(id,&embedded)) || embedded){
        const WCHAR param[]=L"activatibleClassId";
        (void)RoOriginateErrorW(E_INVALIDARG,sizeof(param)/sizeof(*param)-1,param);
        return E_INVALIDARG;
    }
    const WCHAR *name=WindowsGetStringRawBuffer(id,NULL);
    CxEntries it=module->vtable->middle(module),end=module->vtable->last(module);
    for(++it;it<end;++it){
        const CxCreator *entry=*it;
        if(cx_wrl_selected(entry,server) && cx_wrl_name_equal(entry->key.name(),name))
            return entry->create(&flags,entry,&cx_activation_factory,(IUnknown **)out);
    }
    (void)RoOriginateError(CLASS_E_CLASSNOTAVAILABLE,id);
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI cx_wrl_get_factory(CxWrlModule *module,HSTRING id,IActivationFactory **out){
    return cx_wrl_activate(module,NULL,id,5,out); /* InProc | DisableCaching */
}

unsigned char WINAPI cx_wrl_terminate(CxWrlModule *module){
    if(!module)return FALSE;
    const CxWrlMethods *v=module->vtable;
    CxEntries it=v->first(module),end=v->last(module);
    for(++it;it<end;++it){
        if(!*it)continue;
        if(v->count(module))return FALSE;
        SRWLOCK *lock=v->lock(module);
        AcquireSRWLockExclusive(lock);
        void *encoded=(*it)->cache->encoded_factory;
        (*it)->cache->encoded_factory=NULL;
        ReleaseSRWLockExclusive(lock);
        if(encoded){IUnknown *factory=DecodePointer(encoded);IUnknown_Release(factory);}
    }
    return v->count(module)==0;
}

typedef struct CxRegistrar CxRegistrar;
typedef struct { CxWrlModule base; CxRegistrar *owner; } CxWrlView;
typedef struct { void **vtable; CxRegistrar *owner; } CxAbiView;
typedef struct {
    const CxCreator *entry;
    const WCHAR *name;
    DWORD cookie;
} CxRegisteredClass;
struct CxRegistrar {
    IInspectable object;
    volatile LONG refs;
    CxWrlView module;
    CxAbiView abi;
    CxWrlModule **module_slot,*previous;
    void **abi_slot,*previous_abi;
    CxRegistrar *parent,*next;
    CxRegisteredClass *classes;
    UINT com_count,winrt_count;
    RO_REGISTRATION_COOKIE winrt_cookie;
    CxUnregister notify;
    HANDLE event;
    IUnknown *marshal,*context;
    BOOL installed;
};

static CxRegistrar *cx_registrars;
static SRWLOCK cx_registrar_lock;
static const GUID cx_class_factory={1,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static ULONG WINAPI cx_registrar_release(IInspectable *self);

/* 註冊表本身不延長外部 token 的有效期，已進入的啟用回呼保留自己的引用。 */
static BOOL cx_registrar_pin(CxRegistrar *r){
    LONG count=InterlockedCompareExchange(&r->refs,0,0);
    while(count>0){
        LONG previous=InterlockedCompareExchange(&r->refs,count+1,count);
        if(previous==count)return TRUE;
        count=previous;
    }
    return FALSE;
}
static HRESULT WINAPI cx_registered_factory(HSTRING id,IActivationFactory **out){
    if(!out)return E_POINTER;
    *out=NULL;
    BOOL embedded=FALSE;
    if(WindowsIsStringEmpty(id) || FAILED(WindowsStringHasEmbeddedNull(id,&embedded)) || embedded)return E_INVALIDARG;
    const WCHAR *name=WindowsGetStringRawBuffer(id,NULL);
    const CxCreator *entry=NULL;
    CxRegistrar *held=NULL;
    AcquireSRWLockShared(&cx_registrar_lock);
    for(CxRegistrar *r=cx_registrars;r && !held;r=r->next){
        for(UINT i=0;i<r->winrt_count;++i){
            CxRegisteredClass *item=&r->classes[r->com_count+i];
            if(cx_wrl_name_equal(item->name,name) && cx_registrar_pin(r)){
                held=r;entry=item->entry;break;
            }
        }
    }
    ReleaseSRWLockShared(&cx_registrar_lock);
    if(!held)return CLASS_E_CLASSNOTAVAILABLE;
    UINT flags=6; /* OutOfProc | DisableCaching */
    HRESULT hr=entry->create(&flags,entry,&cx_activation_factory,(IUnknown **)out);
    cx_registrar_release(&held->object);
    return hr;
}

static HRESULT WINAPI cx_wrl_register_winrt(CxWrlModule *self,const WCHAR *server,const WCHAR **names,
                                             RO_REGISTRATION_COOKIE *cookie,UINT count){
    (void)self;(void)server;
    if(!cookie)return E_POINTER;
    *cookie=NULL;
    if(!count || !names)return E_INVALIDARG;
    size_t bytes;
    if(__builtin_mul_overflow((size_t)count,sizeof(HSTRING)+sizeof(PFNGETACTIVATIONFACTORY),&bytes))return E_OUTOFMEMORY;
    HSTRING *ids=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,bytes);
    if(!ids)return E_OUTOFMEMORY;
    PFNGETACTIVATIONFACTORY *functions=(PFNGETACTIVATIONFACTORY *)(ids+count);
    HRESULT hr=S_OK;
    for(UINT i=0;i<count && SUCCEEDED(hr);++i){
        if(!names[i])hr=E_INVALIDARG;
        else hr=WindowsCreateString(names[i],(UINT)lstrlenW(names[i]),&ids[i]);
        functions[i]=cx_registered_factory;
    }
    if(SUCCEEDED(hr))hr=RoRegisterActivationFactories(ids,functions,count,cookie);
    for(UINT i=0;i<count;++i)WindowsDeleteString(ids[i]);
    HeapFree(GetProcessHeap(),0,ids);
    return hr;
}
static HRESULT WINAPI cx_wrl_revoke_winrt(CxWrlModule *self,const WCHAR *server,RO_REGISTRATION_COOKIE cookie){
    (void)self;(void)server;
    RoRevokeActivationFactories(cookie);
    return S_OK;
}
static HRESULT WINAPI cx_wrl_revoke_com(CxWrlModule *self,const WCHAR *server,DWORD *cookies,UINT count){
    (void)self;(void)server;
    for(UINT i=0;i<count;++i){
        if(!cookies[i])continue;
        HRESULT hr=CoRevokeClassObject(cookies[i]);
        if(FAILED(hr))return hr;
        cookies[i]=0;
    }
    return S_OK;
}
static HRESULT WINAPI cx_wrl_register_com(CxWrlModule *self,const WCHAR *server,GUID *clsids,
                                           IClassFactory **factories,DWORD *cookies,UINT count){
    if(count && (!clsids || !factories || !cookies))return E_POINTER;
    UINT registered=0;
    HRESULT hr=S_OK;
    while(registered<count){
        hr=CoRegisterClassObject(&clsids[registered],(IUnknown *)factories[registered],
                                 CLSCTX_LOCAL_SERVER,REGCLS_MULTIPLEUSE|REGCLS_SUSPENDED,&cookies[registered]);
        if(FAILED(hr))break;
        ++registered;
    }
    if(SUCCEEDED(hr))hr=CoResumeClassObjects();
    if(FAILED(hr))cx_wrl_revoke_com(self,server,cookies,registered);
    return hr;
}

static CxRegistrar *cx_server_owner(CxWrlModule *module){return ((CxWrlView *)module)->owner;}
static ULONG WINAPI cx_wrl_increment(CxWrlModule *module){(void)module;return CoAddRefServerProcess();}
static ULONG WINAPI cx_wrl_decrement(CxWrlModule *module){
    CxRegistrar *r=cx_server_owner(module);
    BOOL held=cx_registrar_pin(r);
    ULONG remaining=CoReleaseServerProcess();
    if(!remaining){
        if(r->event)SetEvent(r->event);
        else if(r->notify)r->notify();
    }
    if(held)cx_registrar_release(&r->object);
    return remaining;
}
static ULONG WINAPI cx_abi_increment(CxAbiView *view){return cx_wrl_increment(&view->owner->module.base);}
static ULONG WINAPI cx_abi_decrement(CxAbiView *view){return cx_wrl_decrement(&view->owner->module.base);}
static void *cx_abi_methods[]={cx_abi_increment,cx_abi_decrement};
static ULONG WINAPI cx_wrl_count(CxWrlModule *module){
    /* WRL 的外部服務沒有 DLL 卸載計數，Increment／Decrement 使用 COM 的程序計數。 */
    (void)module;return 0;
}
#define CX_FORWARD_MAP(method) \
static CxEntries WINAPI cx_wrl_##method(CxWrlModule *module){ \
    CxWrlModule *base=cx_server_owner(module)->previous;return base->vtable->method(base); \
}
CX_FORWARD_MAP(first)
CX_FORWARD_MAP(middle)
CX_FORWARD_MAP(last)
#undef CX_FORWARD_MAP
static SRWLOCK *WINAPI cx_wrl_lock(CxWrlModule *module){
    CxWrlModule *base=cx_server_owner(module)->previous;return base->vtable->lock(base);
}
static void *__thiscall cx_wrl_destroy(CxWrlModule *module,UINT mode){
    (void)mode;
    cx_registrar_release(&cx_server_owner(module)->object);return module;
}
static const CxWrlMethods cx_wrl_methods={
    cx_wrl_destroy,cx_wrl_increment,cx_wrl_decrement,cx_wrl_count,
    cx_wrl_first,cx_wrl_middle,cx_wrl_last,cx_wrl_lock,
    cx_wrl_register_winrt,cx_wrl_revoke_winrt,cx_wrl_register_com,cx_wrl_revoke_com
};

static HRESULT cx_wrl_index(CxRegistrar *r,const WCHAR *server){
    CxWrlModule *base=r->previous;
    CxEntries first=base->vtable->first(base),middle=base->vtable->middle(base),last=base->vtable->last(base);
    if(!first || !middle || !last || middle<first || last<middle)return E_INVALIDARG;
    size_t size;
    if((size_t)(last-first)>UINT_MAX ||
       __builtin_mul_overflow((size_t)(last-first),sizeof(CxRegisteredClass),&size))return E_OUTOFMEMORY;
    if(!size)return S_OK;
    r->classes=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,size);
    if(!r->classes)return E_OUTOFMEMORY;
    for(CxEntries p=first+1;p<middle;++p)
        if(cx_wrl_selected(*p,server))r->classes[r->com_count++].entry=*p;
    for(CxEntries p=middle+1;p<last;++p){
        if(!cx_wrl_selected(*p,server))continue;
        const WCHAR *name=(*p)->key.name();
        if(!name || !*name)return E_INVALIDARG;
        r->classes[r->com_count+r->winrt_count++]=(CxRegisteredClass){*p,name,0};
    }
    return S_OK;
}

static HRESULT cx_wrl_publish(CxRegistrar *r){
    HRESULT hr=S_OK;
    AcquireSRWLockExclusive(&cx_registrar_lock);
    if(*r->module_slot!=r->previous || *r->abi_slot!=r->previous_abi)hr=E_FAIL;
    for(CxRegistrar *old=cx_registrars;old && SUCCEEDED(hr);old=old->next){
        for(UINT i=0;i<r->winrt_count && SUCCEEDED(hr);++i)
            for(UINT j=0;j<old->winrt_count;++j)
                if(cx_wrl_name_equal(r->classes[r->com_count+i].name,old->classes[old->com_count+j].name)){
                    hr=CO_E_OBJISREG;break;
                }
    }
    if(SUCCEEDED(hr)){
        if(InterlockedCompareExchangePointer((void *volatile *)r->module_slot,&r->module.base,r->previous)!=r->previous)hr=E_FAIL;
        else if(InterlockedCompareExchangePointer((void *volatile *)r->abi_slot,&r->abi,r->previous_abi)!=r->previous_abi){
            InterlockedCompareExchangePointer((void *volatile *)r->module_slot,r->previous,&r->module.base);
            hr=E_FAIL;
        }else{
            r->next=cx_registrars;cx_registrars=r;r->installed=TRUE;
        }
    }
    ReleaseSRWLockExclusive(&cx_registrar_lock);
    return hr;
}

static HRESULT cx_wrl_start_classes(CxRegistrar *r,const WCHAR *server){
    CxWrlModule *module=&r->module.base;
    HRESULT hr=S_OK;
    if(r->com_count){
        size_t bytes;
        if(__builtin_mul_overflow((size_t)r->com_count,sizeof(GUID)+sizeof(IClassFactory *)+sizeof(DWORD),&bytes))
            return E_OUTOFMEMORY;
        GUID *ids=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,bytes);
        if(!ids)return E_OUTOFMEMORY;
        IClassFactory **factories=(IClassFactory **)(ids+r->com_count);
        DWORD *cookies=(DWORD *)(factories+r->com_count);
        for(UINT i=0;i<r->com_count && SUCCEEDED(hr);++i){
            const CxCreator *entry=r->classes[i].entry;
            UINT flags=6;
            ids[i]=*entry->key.clsid;
            hr=entry->create(&flags,entry,&cx_class_factory,(IUnknown **)&factories[i]);
        }
        if(SUCCEEDED(hr))hr=cx_wrl_register_com(module,server,ids,factories,cookies,r->com_count);
        for(UINT i=0;i<r->com_count;++i){
            if(SUCCEEDED(hr)){
                r->classes[i].cookie=cookies[i];
                r->classes[i].entry->cache->cookie.com=cookies[i];
            }
            if(factories[i])IClassFactory_Release(factories[i]);
        }
        HeapFree(GetProcessHeap(),0,ids);
    }
    if(SUCCEEDED(hr) && r->winrt_count){
        const WCHAR **names=HeapAlloc(GetProcessHeap(),0,sizeof(*names)*(size_t)r->winrt_count);
        if(!names)return E_OUTOFMEMORY;
        for(UINT i=0;i<r->winrt_count;++i)names[i]=r->classes[r->com_count+i].name;
        hr=cx_wrl_register_winrt(module,server,names,&r->winrt_cookie,r->winrt_count);
        if(SUCCEEDED(hr))
            for(UINT i=0;i<r->winrt_count;++i)r->classes[r->com_count+i].entry->cache->cookie.winrt=r->winrt_cookie;
        HeapFree(GetProcessHeap(),0,names);
    }
    return hr;
}

static HRESULT WINAPI cx_wrl_stop_here(ComCallData *data){
    CxRegistrar *r=data->pUserDefined;
    if(r->winrt_cookie){
        RoRevokeActivationFactories(r->winrt_cookie);
        for(UINT i=0;i<r->winrt_count;++i){
            CxWrlFactoryCache *cache=r->classes[r->com_count+i].entry->cache;
            InterlockedCompareExchangePointer((void *volatile *)&cache->cookie.winrt,NULL,r->winrt_cookie);
        }
        r->winrt_cookie=NULL;
    }
    for(UINT i=0;i<r->com_count;++i){
        CxRegisteredClass *item=&r->classes[i];
        if(!item->cookie)continue;
        (void)CoRevokeClassObject(item->cookie);
        InterlockedCompareExchange((volatile LONG *)&item->entry->cache->cookie.com,0,(LONG)item->cookie);
        item->cookie=0;
    }
    return S_OK;
}

static ULONG WINAPI cx_registrar_add(IInspectable *self){
    return InterlockedIncrement(&((CxRegistrar *)self)->refs);
}
static HRESULT WINAPI cx_registrar_query(IInspectable *self,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    CxRegistrar *r=(CxRegistrar *)self;
    if(cx_guid_is(iid,&cx_marshal))return winrt_query_ftm((IUnknown *)self,&r->marshal,iid,out);
    if(!cx_guid_is(iid,&cx_unknown) && !cx_guid_is(iid,&cx_inspectable) && !cx_guid_is(iid,&cx_agile))return E_NOINTERFACE;
    cx_registrar_add(self);*out=self;return S_OK;
}
static HRESULT WINAPI cx_registrar_iids(IInspectable *self,ULONG *count,GUID **out){
    return cx_ex_iids(self,count,out);
}
static HRESULT WINAPI cx_registrar_class(IInspectable *self,HSTRING *out){
    (void)self;
    if(!out)return E_POINTER;
    *out=NULL;return S_OK;
}
static HRESULT WINAPI cx_registrar_trust(IInspectable *self,TrustLevel *level){
    (void)self;
    if(!level)return E_POINTER;
    *level=BaseTrust;return S_OK;
}
static IInspectableVtbl cx_registrar_methods={
    cx_registrar_query,cx_registrar_add,cx_registrar_release,cx_registrar_iids,cx_registrar_class,cx_registrar_trust
};

static ULONG WINAPI cx_registrar_release(IInspectable *self){
    CxRegistrar *r=(CxRegistrar *)self;
    ULONG remaining=InterlockedDecrement(&r->refs);
    if(remaining)return remaining;
    if(r->installed){
        /* 先撤銷註冊，這段時間禁止同名的新工廠取得尚未交回的 cookie。 */
        if(!r->context || FAILED(cx_context_call(r->context,cx_wrl_stop_here,r))){
            ComCallData data={0,0,r};
            cx_wrl_stop_here(&data);
        }
        AcquireSRWLockExclusive(&cx_registrar_lock);
        CxRegistrar **link=&cx_registrars;
        while(*link && *link!=r)link=&(*link)->next;
        if(*link)*link=r->next;
        InterlockedCompareExchangePointer((void *volatile *)r->module_slot,r->previous,&r->module.base);
        InterlockedCompareExchangePointer((void *volatile *)r->abi_slot,r->previous_abi,&r->abi);
        ReleaseSRWLockExclusive(&cx_registrar_lock);
    }
    if(r->context)IUnknown_Release(r->context);
    if(r->marshal && r->marshal!=(IUnknown *)(uintptr_t)-1)IUnknown_Release(r->marshal);
    if(r->classes)HeapFree(GetProcessHeap(),0,r->classes);
    if(r->parent)cx_registrar_release(&r->parent->object);
    HeapFree(GetProcessHeap(),0,r);
    return 0;
}

static HRESULT cx_wrl_start(CxWrlModule **module,void **abi,const WCHAR *server,CxUnregister notify,
                            HANDLE event,CxRegistrar **out){
    *out=NULL;
    if(!module || !abi)return E_POINTER;
    CxRegistrar *r=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*r));
    if(!r)return E_OUTOFMEMORY;
    r->object.lpVtbl=&cx_registrar_methods;r->refs=1;
    r->module=(CxWrlView){{&cx_wrl_methods},r};r->abi=(CxAbiView){cx_abi_methods,r};
    r->marshal=(IUnknown *)(uintptr_t)-1;
    r->module_slot=module;r->abi_slot=abi;r->event=event;r->notify=notify;
    AcquireSRWLockShared(&cx_registrar_lock);
    r->previous=*module;r->previous_abi=*abi;
    HRESULT hr=r->previous?S_OK:E_POINTER;
    for(CxRegistrar *old=cx_registrars;old;old=old->next){
        if(&old->module.base!=r->previous)continue;
        if(cx_registrar_pin(old))r->parent=old;
        else hr=E_FAIL;
        break;
    }
    ReleaseSRWLockShared(&cx_registrar_lock);
    if(SUCCEEDED(hr))hr=cx_wrl_index(r,server);
    if(SUCCEEDED(hr))(void)CoGetObjectContext(&cx_context_callback,(void **)&r->context);
    if(SUCCEEDED(hr))hr=cx_wrl_publish(r);
    if(SUCCEEDED(hr))hr=cx_wrl_start_classes(r,server);
    if(FAILED(hr))cx_registrar_release(&r->object);
    else *out=r;
    return hr;
}

IInspectable *WINAPI cx_wrl_register(CxWrlModule **module,void **abi,CxUnregister notify){
    CxRegistrar *r=NULL;
    cx_check(cx_wrl_start(module,abi,NULL,notify,NULL,&r));
    return &r->object;
}
void WINAPI cx_wrl_run(CxWrlModule **module,void **abi,const WCHAR *server){
    HANDLE event=CreateEventW(NULL,FALSE,FALSE,NULL);
    if(!event)cx_raise(HRESULT_FROM_WIN32(GetLastError()));
    CxRegistrar *r=NULL;
    HRESULT hr=cx_wrl_start(module,abi,server,NULL,event,&r);
    if(SUCCEEDED(hr)){
        DWORD status;
        do{status=WaitForMultipleObjectsEx(1,&event,TRUE,INFINITE,TRUE);}while(status==WAIT_IO_COMPLETION);
        if(status!=WAIT_OBJECT_0)hr=status==WAIT_FAILED?HRESULT_FROM_WIN32(GetLastError()):E_UNEXPECTED;
        cx_registrar_release(&r->object);
    }
    CloseHandle(event);cx_check(hr);
}

void WINAPI cx_wrl_run_application(CxWrlModule **module,void **abi,const WCHAR *name){
    /* 桌面 C++/CX 的保留入口以具型別的 Platform::NotImplementedException 結束。 */
    (void)module;(void)abi;(void)name;
    cx_raise(E_NOTIMPL);
}
