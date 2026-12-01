static const GUID cx_context_callback={0x1da,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID cx_activation_factory={0x35,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID cx_apartment_shutdown={0xa2f05a09,0x27a2,0x42b5,{0xbc,0x0e,0xac,0x16,0x3e,0xf4,0x9d,0x9b}};

typedef struct CxShutdown {
    IApartmentShutdown iface;
    volatile LONG refs;
    void (*notify)(struct CxShutdown *,UINT64);
    void (*dispose)(struct CxShutdown *);
} CxShutdown;

static ULONG WINAPI cx_shutdown_add(IApartmentShutdown *self){
    return InterlockedIncrement(&((CxShutdown *)self)->refs);
}
static ULONG WINAPI cx_shutdown_release(IApartmentShutdown *self){
    CxShutdown *holder=(CxShutdown *)self;
    ULONG left=InterlockedDecrement(&holder->refs);
    if(!left){
        if(holder->dispose)holder->dispose(holder);
        HeapFree(GetProcessHeap(),0,holder);
    }
    return left;
}
static HRESULT WINAPI cx_shutdown_query(IApartmentShutdown *self,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!cx_guid_is(iid,&cx_unknown) && !cx_guid_is(iid,&cx_apartment_shutdown) && !cx_guid_is(iid,&cx_agile))return E_NOINTERFACE;
    cx_shutdown_add(self);*out=self;
    return S_OK;
}
static void WINAPI cx_shutdown_notify(IApartmentShutdown *self,UINT64 id){
    CxShutdown *holder=(CxShutdown *)self;
    holder->notify(holder,id);
}
static IApartmentShutdownVtbl cx_shutdown_methods={cx_shutdown_query,cx_shutdown_add,cx_shutdown_release,cx_shutdown_notify};

static void cx_shutdown_init(CxShutdown *holder,void (*notify)(CxShutdown *,UINT64),void (*dispose)(CxShutdown *)){
    holder->iface.lpVtbl=&cx_shutdown_methods;
    holder->refs=1;holder->notify=notify;holder->dispose=dispose;
}

IUnknown *WINAPI cx_get_context(void){
    IUnknown *context=NULL;
    cx_check(CoGetObjectContext(&cx_context_callback,(void **)&context));
    return context;
}

static HRESULT cx_context_call(IUnknown *context,PFNCONTEXTCALL function,void *payload){
    if(!context)return E_POINTER;
    IContextCallback *callback=NULL;
    HRESULT hr=IUnknown_QueryInterface(context,&cx_context_callback,(void **)&callback);
    if(SUCCEEDED(hr)){
        ComCallData data={0,0,payload};
        hr=IContextCallback_ContextCallback(callback,function,&data,&cx_context_callback,5,NULL);
        IContextCallback_Release(callback);
    }
    return hr;
}

typedef struct { IUnknown *source; REFIID iid; IStream *stream; } CxMarshalRequest;

static HRESULT WINAPI cx_marshal_here(ComCallData *data){
    CxMarshalRequest *request=data->pUserDefined;
    return CoMarshalInterThreadInterfaceInStream(request->iid,request->source,&request->stream);
}

HRESULT WINAPI cx_get_proxy(IUnknown *source,REFIID iid,IUnknown *context,IUnknown **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!source || !iid)return E_POINTER;
    CxMarshalRequest request={source,iid,NULL};
    HRESULT hr=cx_context_call(context,cx_marshal_here,&request);
    if(FAILED(hr))return hr;
    return CoGetInterfaceAndReleaseStream(request.stream,iid,(void **)out);
}

static HRESULT WINAPI cx_release_here(ComCallData *data){
    IUnknown_Release((IUnknown *)data->pUserDefined);
    return S_OK;
}

HRESULT WINAPI cx_release_in_context(IUnknown *object,IUnknown *context){
    return object?cx_context_call(context,cx_release_here,object):E_POINTER;
}

// 只有實際跨公寓取用才封送。INoMarshal 的物件在來源公寓仍可正常使用。
typedef struct {
    CxShutdown shutdown;
    IUnknown *object,*context;
    ULONG_PTR token;
    APARTMENT_SHUTDOWN_REGISTRATION_COOKIE cookie;
} CxBoundReference;
typedef struct {
    IUnknown *agile;
    IAgileReference *marshaled;
    CxBoundReference *bound;
} CxApartmentReference;

static void cx_bound_shutdown(CxShutdown *self,UINT64 id){
    (void)id;
    CxBoundReference *bound=(CxBoundReference *)self;
    IUnknown *object=InterlockedExchangePointer((void *volatile *)&bound->object,NULL);
    if(object)IUnknown_Release(object);
}
static void cx_bound_dispose(CxShutdown *self){
    CxBoundReference *bound=(CxBoundReference *)self;
    if(bound->context)IUnknown_Release(bound->context);
}
static HRESULT WINAPI cx_bound_drop_here(ComCallData *data){
    cx_bound_shutdown(data->pUserDefined,0);
    return S_OK;
}

static HRESULT cx_capture(CxApartmentReference *ref,IUnknown *object){
    IUnknown *agile=NULL;
    if(SUCCEEDED(IUnknown_QueryInterface(object,&cx_agile,(void **)&agile))){
        IUnknown_AddRef(object);ref->agile=object;
        IUnknown_Release(agile);
        return S_OK;
    }
    HRESULT hr=RoGetAgileReference(AGILEREFERENCE_DELAYEDMARSHAL,&cx_unknown,object,&ref->marshaled);
    if(hr!=CO_E_NOT_SUPPORTED)return hr;
    CxBoundReference *bound=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*bound));
    if(!bound)return E_OUTOFMEMORY;
    cx_shutdown_init(&bound->shutdown,cx_bound_shutdown,cx_bound_dispose);
    hr=CoGetObjectContext(&cx_context_callback,(void **)&bound->context);
    if(SUCCEEDED(hr))hr=CoGetContextToken(&bound->token);
    if(SUCCEEDED(hr)){
        UINT64 id;
        IUnknown_AddRef(object);bound->object=object;
        hr=RoRegisterForApartmentShutdown(&bound->shutdown.iface,&id,&bound->cookie);
    }
    if(SUCCEEDED(hr))ref->bound=bound;
    else{cx_bound_shutdown(&bound->shutdown,0);cx_shutdown_release(&bound->shutdown.iface);}
    return hr;
}

static BOOL cx_bound_origin(const CxBoundReference *bound){
    ULONG_PTR token;
    return SUCCEEDED(CoGetContextToken(&token)) && token==bound->token;
}

static void cx_drop_reference(CxApartmentReference *ref,BOOL in_origin){
    if(ref->agile)IUnknown_Release(ref->agile);
    if(ref->marshaled)IAgileReference_Release(ref->marshaled);
    CxBoundReference *bound=ref->bound;
    if(bound){
        if(in_origin || cx_bound_origin(bound))cx_bound_shutdown(&bound->shutdown,0);
        else if(InterlockedCompareExchangePointer((void *volatile *)&bound->object,NULL,NULL))
            (void)cx_context_call(bound->context,cx_bound_drop_here,bound);
        // 與關閉回呼交錯時，只由成功取走引用的一端在來源公寓 Release。
        if(!InterlockedCompareExchangePointer((void *volatile *)&bound->object,NULL,NULL))
            (void)RoUnregisterForApartmentShutdown(bound->cookie);
        cx_shutdown_release(&bound->shutdown.iface);
    }
}

static HRESULT cx_reference_query(CxApartmentReference *ref,REFIID iid,void **out){
    if(ref->marshaled){
        IUnknown *local=NULL;
        HRESULT hr=IAgileReference_Resolve(ref->marshaled,&cx_unknown,(void **)&local);
        if(SUCCEEDED(hr)){
            hr=IUnknown_QueryInterface(local,iid,out);
            IUnknown_Release(local);
        }
        return hr;
    }
    if(ref->agile)return IUnknown_QueryInterface(ref->agile,iid,out);
    CxBoundReference *bound=ref->bound;
    IUnknown *object=InterlockedCompareExchangePointer((void *volatile *)&bound->object,NULL,NULL);
    if(!object)return RPC_E_DISCONNECTED;
    return cx_bound_origin(bound)?IUnknown_QueryInterface(object,iid,out):CO_E_NOT_SUPPORTED;
}

WCHAR **__cdecl cx_command_arguments(int *count){
    if(!count)return NULL;
    *count=0;
    if(_configure_wide_argv(_crt_argv_unexpanded_arguments))return NULL;
    *count=*__p___argc();
    return *__p___wargv();
}
