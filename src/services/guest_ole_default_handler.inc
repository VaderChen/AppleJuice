// 預設處理常式與來源伺服器各自持有 COM 參照。呈現使用既有資料快取。
typedef struct DefaultHandler DefaultHandler;
static const CLSID ole_link_class={X64ARM_OLE_LINK_CLASS,0,0,{0xc0,0,0,0,0,0,0,0x46}};
typedef struct LinkState {
    IMoniker *absolute,*relative;
    CLSID source_class;
    DWORD options;
    FILETIME local_update,local_check,remote_update;
    BOOL enabled,dirty;
} LinkState;
typedef struct HandlerEvents {
    IAdviseSink iface;
    LONG refs;
    DefaultHandler *owner;
} HandlerEvents;

struct DefaultHandler {
    IUnknown inner;
    IUnknown *outer;
    IOleObject object;
    IPersistStorage persist;
    IDataObject data;
    IRunnableObject runnable;
    IOleLink link;
    LinkState source;
    LONG refs;
    CLSID clsid;
    Package *cache;
    IClassFactory *factory;
    IOleObject *server;
    IPersistStorage *server_storage;
    IDataObject *server_data;
    IOleContainer *locked_container;
    HandlerEvents *events;
    DWORD advise_connection,running_locks;
    WCHAR *host_app,*host_object;
    BOOL starting,stopping,changing_site,loaded,contained;
};

#define HANDLER_OWNER(self,member) ((DefaultHandler *)((char *)(self)-offsetof(DefaultHandler,member)))

static void link_release_names(LinkState *source);
static HRESULT link_read_storage(IStorage *storage,LinkState *source);
static HRESULT link_write_storage(DefaultHandler *handler,IStorage *storage);
static HRESULT link_open_source(DefaultHandler *handler,IBindCtx *context,DWORD flags,BOOL only_running,IOleObject **out);
static HRESULT link_refresh(DefaultHandler *handler,IBindCtx *context);
static void link_rename_source(DefaultHandler *handler,IMoniker *moniker);
static HRESULT link_is_current(DefaultHandler *handler);
static BOOL link_source_format(DefaultHandler *handler,CLIPFORMAT format);
static HRESULT link_check_format(DefaultHandler *handler,const FORMATETC *format);
static HRESULT link_clipboard_stream(DefaultHandler *handler,IStream *stream);

static IUnknown *handler_controller(DefaultHandler *handler) {
    return handler->outer?handler->outer:&handler->inner;
}
static ULONG WINAPI handler_retain(IUnknown *self) {
    return (ULONG)InterlockedIncrement(&HANDLER_OWNER(self,inner)->refs);
}
static HRESULT handler_lock_container(IOleClientSite *site,IOleContainer *held,IOleContainer **out) {
    *out=NULL;
    if(!site)return S_OK;
    IOleContainer *container=NULL;
    HRESULT hr=IOleClientSite_GetContainer(site,&container);
    if(hr==E_NOINTERFACE || hr==E_NOTIMPL || (SUCCEEDED(hr) && !container))return S_OK;
    if(FAILED(hr))return hr;
    if(container==held){
        IOleContainer_Release(container);
        *out=held;
        return S_OK;
    }
    hr=IOleContainer_LockContainer(container,TRUE);
    if(FAILED(hr))IOleContainer_Release(container);
    else *out=container;
    return hr;
}
static void handler_unlock_container(IOleContainer *container) {
    if(!container)return;
    (void)IOleContainer_LockContainer(container,FALSE);
    IOleContainer_Release(container);
}
static void handler_disconnect(DefaultHandler *handler) {
    IOleObject *server=handler->server;
    IPersistStorage *storage=handler->server_storage;
    IDataObject *data=handler->server_data;
    IOleContainer *container=handler->locked_container;
    const DWORD cookie=handler->advise_connection;
    handler->server=NULL;handler->server_storage=NULL;handler->server_data=NULL;
    handler->locked_container=NULL;
    handler->advise_connection=0;handler->running_locks=0;
    disconnect_running_cache(handler->cache);
    if(server && cookie)IOleObject_Unadvise(server,cookie);
    handler_unlock_container(container);
    if(data)IDataObject_Release(data);
    if(storage)IPersistStorage_Release(storage);
    if(server)IOleObject_Release(server);
}
static ULONG WINAPI events_retain(IAdviseSink *self) {
    return (ULONG)InterlockedIncrement(&((HandlerEvents *)self)->refs);
}
static ULONG WINAPI events_release(IAdviseSink *self) {
    const ULONG refs=(ULONG)InterlockedDecrement(&((HandlerEvents *)self)->refs);
    if(!refs){deallocate(self);InterlockedDecrement(&objects);}
    return refs;
}
static HRESULT WINAPI events_query(IAdviseSink *self,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if(!IsEqualIID(iid,&IID_IUnknown) && !IsEqualIID(iid,&IID_IAdviseSink))return E_NOINTERFACE;
    *out=self;events_retain(self);return S_OK;
}
static ULONG WINAPI handler_release(IUnknown *self) {
    DefaultHandler *handler=HANDLER_OWNER(self,inner);
    const ULONG refs=(ULONG)InterlockedDecrement(&handler->refs);
    if(!refs){
        handler->stopping=TRUE;
        if(handler->events)handler->events->owner=NULL;
        if(handler->cache)handler_disconnect(handler);
        if(handler->events)events_release(&handler->events->iface);
        if(handler->factory)IClassFactory_Release(handler->factory);
        if(handler->cache)release(handler->cache);
        link_release_names(&handler->source);
        deallocate(handler->host_app);deallocate(handler->host_object);deallocate(handler);
        InterlockedDecrement(&objects);
    }
    return refs;
}
static HRESULT WINAPI handler_query(IUnknown *self,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    DefaultHandler *handler=HANDLER_OWNER(self,inner);
    if(IsEqualIID(iid,&IID_IUnknown)){*out=self;handler_retain(self);return S_OK;}
    if(IsEqualIID(iid,&IID_IOleObject))*out=&handler->object;
    else if(IsEqualIID(iid,&IID_IPersistStorage) || IsEqualIID(iid,&IID_IPersist))*out=&handler->persist;
    else if(IsEqualIID(iid,&IID_IRunnableObject))*out=&handler->runnable;
    else if(IsEqualIID(iid,&IID_IDataObject))*out=&handler->data;
    else if(handler->source.enabled && IsEqualIID(iid,&IID_IOleLink))*out=&handler->link;
    else if(IsEqualIID(iid,&IID_IOleCache) || IsEqualIID(iid,&IID_IOleCache2) || IsEqualIID(iid,&IID_IOleCacheControl) ||
            IsEqualIID(iid,&IID_IViewObject) || IsEqualIID(iid,&IID_IViewObject2))return query(handler->cache,iid,out);
    else return E_NOINTERFACE;
    IUnknown_AddRef(handler_controller(handler));
    return S_OK;
}

static IUnknownVtbl handler_inner_methods={handler_query,handler_retain,handler_release};
#define HANDLER_UNKNOWN(name,type,member) \
    static HRESULT WINAPI name##_query(type *self,REFIID iid,void **out){return IUnknown_QueryInterface(handler_controller(HANDLER_OWNER(self,member)),iid,out);} \
    static ULONG WINAPI name##_retain(type *self){return IUnknown_AddRef(handler_controller(HANDLER_OWNER(self,member)));} \
    static ULONG WINAPI name##_release(type *self){return IUnknown_Release(handler_controller(HANDLER_OWNER(self,member)));}
HANDLER_UNKNOWN(handler_object,IOleObject,object)
HANDLER_UNKNOWN(handler_storage,IPersistStorage,persist)
HANDLER_UNKNOWN(handler_data,IDataObject,data)
HANDLER_UNKNOWN(handler_runnable,IRunnableObject,runnable)
HANDLER_UNKNOWN(handler_link,IOleLink,link)
#undef HANDLER_UNKNOWN

static void WINAPI events_data(IAdviseSink *self,FORMATETC *format,STGMEDIUM *medium) {
    (void)format;(void)medium;
    DefaultHandler *handler=((HandlerEvents *)self)->owner;
    if(handler && handler->cache->data_advises){
        handler_retain(&handler->inner);
        IDataAdviseHolder_SendOnDataChange(handler->cache->data_advises,&handler->data,0,0);
        handler_release(&handler->inner);
    }
}
static void WINAPI events_view(IAdviseSink *self,DWORD aspect,LONG index) {
    (void)index;
    DefaultHandler *handler=((HandlerEvents *)self)->owner;
    if(handler && handler->cache->view_aspect==aspect){
        handler_retain(&handler->inner);
        notify_view(handler->cache);
        handler_release(&handler->inner);
    }
}
static void WINAPI events_rename(IAdviseSink *self,IMoniker *moniker) {
    DefaultHandler *handler=((HandlerEvents *)self)->owner;
    if(handler){
        handler_retain(&handler->inner);
        if(handler->source.enabled)link_rename_source(handler,moniker);
        else (void)object_set_moniker(&handler->cache->object,OLEWHICHMK_OBJFULL,moniker);
        handler_release(&handler->inner);
    }
}
static void WINAPI events_save(IAdviseSink *self) {
    DefaultHandler *handler=((HandlerEvents *)self)->owner;
    if(handler && handler->cache->advises){
        handler_retain(&handler->inner);
        IOleAdviseHolder_SendOnSave(handler->cache->advises);
        handler_release(&handler->inner);
    }
}
static void WINAPI events_close(IAdviseSink *self) {
    DefaultHandler *handler=((HandlerEvents *)self)->owner;
    if(!handler || !handler->server || handler->stopping || handler->starting)return;
    handler_retain(&handler->inner);
    handler->stopping=TRUE;
    handler_disconnect(handler);
    handler->stopping=FALSE;
    if(handler->cache->advises)IOleAdviseHolder_SendOnClose(handler->cache->advises);
    handler_release(&handler->inner);
}
static IAdviseSinkVtbl handler_events_methods={events_query,events_retain,events_release,events_data,events_view,
    events_rename,events_save,events_close};

static BOOL unavailable_advice(HRESULT hr) {
    return hr==E_NOTIMPL || hr==OLE_E_ADVISENOTSUPPORTED;
}
static HRESULT handler_refresh(DefaultHandler *handler,DWORD flags) {
    if(!handler->server_data)return S_OK;
    const HRESULT hr=update_presentations(handler->cache,handler->server_data,flags);
    return hr==CACHE_E_NOCACHE_UPDATED?S_OK:hr;
}
static HRESULT handler_start_bound(DefaultHandler *handler,IBindCtx *context,DWORD flags,BOOL only_running) {
    if(handler->starting || handler->stopping)return E_UNEXPECTED;
    if(handler->server)return S_OK;
    handler->starting=TRUE;
    IOleObject *server=NULL;
    const BOOL linked=handler->source.enabled;
    HRESULT hr=linked?link_open_source(handler,context,flags,only_running,&server):
        handler->factory?IClassFactory_CreateInstance(handler->factory,NULL,&IID_IOleObject,(void **)&server):
            CoCreateInstance(&handler->clsid,NULL,CLSCTX_LOCAL_SERVER,&IID_IOleObject,(void **)&server);
    if(hr==S_FALSE && !server){handler->starting=FALSE;return S_FALSE;}
    if(SUCCEEDED(hr) && !server)hr=E_NOINTERFACE;
    if(SUCCEEDED(hr)){
        handler->server=server;
        if(!linked)hr=IOleObject_QueryInterface(server,&IID_IPersistStorage,(void **)&handler->server_storage);
    }
    if(SUCCEEDED(hr))hr=IOleObject_QueryInterface(server,&IID_IDataObject,(void **)&handler->server_data);
    if(SUCCEEDED(hr) && !linked && handler->cache->site)
        hr=IOleObject_SetClientSite(server,handler->cache->site);
    if(SUCCEEDED(hr) && !linked && handler->cache->storage){
        if(handler->loaded)hr=IPersistStorage_Load(handler->server_storage,handler->cache->storage);
        else hr=IPersistStorage_InitNew(handler->server_storage,handler->cache->storage);
    }
    if(SUCCEEDED(hr) && !linked && handler->host_app)hr=IOleObject_SetHostNames(server,handler->host_app,handler->host_object);
    for(unsigned which=0;!linked && which<3 && SUCCEEDED(hr);++which)
        if(handler->cache->monikers[which])
            hr=IOleObject_SetMoniker(server,which+OLEWHICHMK_CONTAINER,handler->cache->monikers[which]);
    if(SUCCEEDED(hr) && !linked && handler->contained)hr=OleSetContainedObject((IUnknown *)server,TRUE);
    if(SUCCEEDED(hr))hr=handler_lock_container(handler->cache->site,NULL,&handler->locked_container);
    if(SUCCEEDED(hr)){
        hr=IOleObject_Advise(server,&handler->events->iface,&handler->advise_connection);
        if(unavailable_advice(hr))hr=S_OK;
    }
    if(SUCCEEDED(hr) && (!linked || handler->source.options==OLEUPDATE_ALWAYS)){
        hr=cache_on_run(&handler->cache->cache_control,handler->server_data);
        if(SUCCEEDED(hr))hr=handler_refresh(handler,UPDFCACHE_NORMALCACHE|UPDFCACHE_ONLYIFBLANK);
    }
    if(FAILED(hr))handler_disconnect(handler);
    handler->starting=FALSE;
    return hr;
}
static HRESULT handler_start(DefaultHandler *handler) {
    return handler_start_bound(handler,NULL,0,FALSE);
}

static HRESULT WINAPI handler_site(IOleObject *self,IOleClientSite *site) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(handler->starting || handler->stopping || handler->changing_site)return E_UNEXPECTED;
    if(handler->cache->site==site)return S_OK;
    IOleObject *server=handler->server;
    if(!server)return object_set_site(&handler->cache->object,site);
    handler->changing_site=TRUE;
    IOleObject_AddRef(server);
    IOleContainer *old=handler->locked_container,*next=NULL;
    HRESULT hr=handler_lock_container(site,old,&next);
    if(SUCCEEDED(hr) && handler->server==server && !handler->source.enabled)hr=IOleObject_SetClientSite(server,site);
    if(SUCCEEDED(hr)){
        if(handler->server==server){
            handler->locked_container=next;
            if(old!=next)handler_unlock_container(old);
        }else if(old!=next)handler_unlock_container(next);
        hr=object_set_site(&handler->cache->object,site);
    }else if(old!=next)handler_unlock_container(next);
    IOleObject_Release(server);
    handler->changing_site=FALSE;
    return hr;
}
static HRESULT WINAPI handler_get_site(IOleObject *self,IOleClientSite **site) {
    return object_site(&HANDLER_OWNER(self,object)->cache->object,site);
}
static WCHAR *handler_copy_name(const WCHAR *name) {
    if(!name)return NULL;
    const SIZE_T size=((SIZE_T)lstrlenW(name)+1)*sizeof(WCHAR);
    WCHAR *copy=allocate(size);
    if(copy)memcpy(copy,name,size);
    return copy;
}
static HRESULT WINAPI handler_names(IOleObject *self,LPCOLESTR app,LPCOLESTR name) {
    if(!app)return E_INVALIDARG;
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    WCHAR *new_app=handler_copy_name(app),*new_name=handler_copy_name(name);
    HRESULT hr=!new_app || (name && !new_name)?E_OUTOFMEMORY:S_OK;
    if(SUCCEEDED(hr) && handler->server && !handler->source.enabled)hr=IOleObject_SetHostNames(handler->server,new_app,new_name);
    if(FAILED(hr)){deallocate(new_app);deallocate(new_name);return hr;}
    deallocate(handler->host_app);deallocate(handler->host_object);
    handler->host_app=new_app;handler->host_object=new_name;
    return S_OK;
}
static HRESULT WINAPI handler_close(IOleObject *self,DWORD mode) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(mode>OLECLOSE_PROMPTSAVE)return E_INVALIDARG;
    if(handler->starting || handler->stopping)return E_UNEXPECTED;
    if(!handler->server)return S_OK;
    handler->stopping=TRUE;
    HRESULT hr=mode==OLECLOSE_NOSAVE?S_OK:cache_on_stop(&handler->cache->cache_control);
    if(SUCCEEDED(hr) && !handler->source.enabled)hr=IOleObject_Close(handler->server,mode);
    if(SUCCEEDED(hr))handler_disconnect(handler);
    else if(!handler->cache->running_source && handler->server_data)
        (void)cache_on_run(&handler->cache->cache_control,handler->server_data);
    handler->stopping=FALSE;
    if(SUCCEEDED(hr) && handler->cache->advises)IOleAdviseHolder_SendOnClose(handler->cache->advises);
    return hr;
}

// 保留客體 vtable ABI，並在回呼期間持有伺服器，避免同步 OnClose 提前釋放它。
#define HANDLER_SERVER_CALL(handler,method,fallback,...) do { \
    IOleObject *server=(handler)->server; \
    if(!server)return (fallback); \
    IOleObject_AddRef(server); \
    const HRESULT status=IOleObject_##method(server,__VA_ARGS__); \
    IOleObject_Release(server); \
    return status; \
} while(0)
static HRESULT WINAPI handler_moniker_set(IOleObject *self,DWORD which,IMoniker *moniker) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(which<OLEWHICHMK_CONTAINER || which>OLEWHICHMK_OBJFULL)return E_INVALIDARG;
    if(handler->server && !handler->source.enabled){
        const HRESULT hr=IOleObject_SetMoniker(handler->server,which,moniker);
        if(FAILED(hr))return hr;
    }
    return object_set_moniker(&handler->cache->object,which,moniker);
}
static HRESULT WINAPI handler_moniker_get(IOleObject *self,DWORD assign,DWORD which,IMoniker **out) {
    return object_moniker(&HANDLER_OWNER(self,object)->cache->object,assign,which,out);
}
static HRESULT WINAPI handler_init_data(IOleObject *self,IDataObject *data,BOOL create,DWORD reserved) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(reserved)return E_INVALIDARG;
    if(handler->source.enabled)return OLE_E_STATIC;
    const HRESULT hr=handler_start(handler);
    if(FAILED(hr))return hr;
    HANDLER_SERVER_CALL(handler,InitFromData,OLE_E_NOTRUNNING,data,create,reserved);
}
static HRESULT WINAPI handler_clipboard(IOleObject *self,DWORD reserved,IDataObject **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(reserved)return E_INVALIDARG;
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(handler->server && !handler->source.enabled){HANDLER_SERVER_CALL(handler,GetClipboardData,OLE_E_NOTRUNNING,reserved,out);}
    if(!handler->cache->storage)return OLE_E_BLANK;
    return handler_query(&handler->inner,&IID_IDataObject,(void **)out);
}
static HRESULT WINAPI handler_verb(IOleObject *self,LONG verb,LPMSG msg,IOleClientSite *site,LONG index,HWND parent,LPCRECT rect) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(verb==OLEIVERB_HIDE && !handler->server)return S_OK;
    const HRESULT hr=handler_start(handler);
    if(FAILED(hr))return hr;
    HANDLER_SERVER_CALL(handler,DoVerb,OLE_E_NOTRUNNING,verb,msg,handler->source.enabled?NULL:site,index,parent,rect);
}
static HRESULT WINAPI handler_verbs(IOleObject *self,IEnumOLEVERB **out) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    HANDLER_SERVER_CALL(handler,EnumVerbs,OleRegEnumVerbs(&handler->clsid,out),out);
}
static HRESULT WINAPI handler_update(IOleObject *self) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(handler->source.enabled)return link_refresh(handler,NULL);
    HRESULT hr=handler_start(handler);
    if(FAILED(hr))return hr;
    IOleObject *server=handler->server;
    IOleObject_AddRef(server);
    hr=IOleObject_Update(server);
    IOleObject_Release(server);
    return SUCCEEDED(hr)?handler_refresh(handler,UPDFCACHE_ALLBUTNODATACACHE):hr;
}
static HRESULT WINAPI handler_current(IOleObject *self) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(handler->source.enabled)return link_is_current(handler);
    IOleObject *server=handler->server;
    if(!server)return OLE_E_NOTRUNNING;
    IOleObject_AddRef(server);
    const HRESULT hr=IOleObject_IsUpToDate(server);
    IOleObject_Release(server);
    return hr;
}
static HRESULT handler_class(DefaultHandler *handler,CLSID *out) {
    if(!out)return E_POINTER;
    *out=handler->clsid;return S_OK;
}
static HRESULT WINAPI handler_user_class(IOleObject *self,CLSID *out) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(!out)return E_POINTER;
    if(handler->source.enabled && !IsEqualCLSID(&handler->source.source_class,&CLSID_NULL)){
        *out=handler->source.source_class;return S_OK;
    }
    return handler_class(handler,out);
}
static HRESULT WINAPI handler_type(IOleObject *self,DWORD kind,LPOLESTR *out) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    HANDLER_SERVER_CALL(handler,GetUserType,OleRegGetUserType(&handler->clsid,kind,out),kind,out);
}
static HRESULT WINAPI handler_extent_set(IOleObject *self,DWORD aspect,SIZEL *extent) {
    if(HANDLER_OWNER(self,object)->source.enabled)return OLE_E_STATIC;
    HANDLER_SERVER_CALL(HANDLER_OWNER(self,object),SetExtent,OLE_E_NOTRUNNING,aspect,extent);
}
static HRESULT WINAPI handler_extent_get(IOleObject *self,DWORD aspect,SIZEL *extent) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    HANDLER_SERVER_CALL(handler,GetExtent,picture_extent(handler->cache,aspect,extent),aspect,extent);
}
static HRESULT WINAPI handler_object_advise(IOleObject *self,IAdviseSink *sink,DWORD *cookie) {
    return object_advise(&HANDLER_OWNER(self,object)->cache->object,sink,cookie);
}
static HRESULT WINAPI handler_object_unadvise(IOleObject *self,DWORD cookie) {
    return object_unadvise(&HANDLER_OWNER(self,object)->cache->object,cookie);
}
static HRESULT WINAPI handler_enum_advise(IOleObject *self,IEnumSTATDATA **out) {
    return object_enum_advise(&HANDLER_OWNER(self,object)->cache->object,out);
}
static HRESULT WINAPI handler_misc(IOleObject *self,DWORD aspect,DWORD *flags) {
    DefaultHandler *handler=HANDLER_OWNER(self,object);
    if(handler->source.enabled){
        if(!flags)return E_POINTER;
        IOleObject *server=handler->server;
        *flags=0;
        if(server){
            IOleObject_AddRef(server);
            const HRESULT hr=IOleObject_GetMiscStatus(server,aspect,flags);
            IOleObject_Release(server);
            if(FAILED(hr))return hr;
        }
        *flags|=OLEMISC_ISLINKOBJECT;
        return S_OK;
    }
    HANDLER_SERVER_CALL(handler,GetMiscStatus,OleRegGetMiscStatus(&handler->clsid,aspect,flags),aspect,flags);
}
static HRESULT WINAPI handler_colors(IOleObject *self,LOGPALETTE *palette) {
    HANDLER_SERVER_CALL(HANDLER_OWNER(self,object),SetColorScheme,OLE_E_NOTRUNNING,palette);
}
#undef HANDLER_SERVER_CALL

static HRESULT WINAPI handler_persist_class(IPersistStorage *self,CLSID *out) {
    return handler_class(HANDLER_OWNER(self,persist),out);
}
static HRESULT WINAPI handler_dirty(IPersistStorage *self) {
    DefaultHandler *handler=HANDLER_OWNER(self,persist);
    if(handler->cache->cache_dirty || handler->source.dirty)return S_OK;
    IPersistStorage *server=handler->server_storage;
    if(!server)return S_FALSE;
    IPersistStorage_AddRef(server);
    const HRESULT hr=IPersistStorage_IsDirty(server);
    IPersistStorage_Release(server);
    return hr;
}
static HRESULT handler_storage_assign(DefaultHandler *handler,IStorage *storage,BOOL load) {
    if(!storage)return E_POINTER;
    if(handler->cache->storage)return CO_E_ALREADYINITIALIZED;
    LinkState incoming={0};
    if(load && handler->source.enabled){
        const HRESULT hr=link_read_storage(storage,&incoming);
        if(FAILED(hr))return hr;
    }
    IPersistStorage *server=handler->server_storage;
    HRESULT hr=S_OK;
    if(server){
        IPersistStorage_AddRef(server);
        hr=load?IPersistStorage_Load(server,storage):IPersistStorage_InitNew(server,storage);
    }
    if(SUCCEEDED(hr)){
        hr=load?storage_load(&handler->cache->persist,storage):storage_init(&handler->cache->persist,storage);
        if(SUCCEEDED(hr))handler->loaded=load;
        else if(server && handler->server_storage==server)(void)IPersistStorage_HandsOffStorage(server);
    }
    if(server)IPersistStorage_Release(server);
    if(SUCCEEDED(hr) && incoming.enabled){
        link_release_names(&handler->source);
        handler->source=incoming;
    }else link_release_names(&incoming);
    return hr;
}
static HRESULT WINAPI handler_storage_init(IPersistStorage *self,IStorage *storage) {
    return handler_storage_assign(HANDLER_OWNER(self,persist),storage,FALSE);
}
static HRESULT WINAPI handler_storage_load(IPersistStorage *self,IStorage *storage) {
    return handler_storage_assign(HANDLER_OWNER(self,persist),storage,TRUE);
}
static HRESULT WINAPI handler_storage_save(IPersistStorage *self,IStorage *storage,BOOL same) {
    DefaultHandler *handler=HANDLER_OWNER(self,persist);
    IStorage *original=handler->cache->storage;
    if(!storage && same)storage=original;
    if(!storage)return E_POINTER;
    IPersistStorage *server=handler->server_storage;
    HRESULT hr=S_OK;
    if(server){
        IPersistStorage_AddRef(server);
        hr=IPersistStorage_Save(server,storage,same);
    }else if(original && original!=storage)hr=IStorage_CopyTo(original,0,NULL,NULL,storage);
    if(SUCCEEDED(hr)){
        hr=storage_save(&handler->cache->persist,storage,same);
        if(SUCCEEDED(hr) && handler->source.enabled)hr=link_write_storage(handler,storage);
        if(FAILED(hr) && server && handler->server_storage==server)(void)IPersistStorage_SaveCompleted(server,NULL);
    }
    if(server)IPersistStorage_Release(server);
    return hr;
}
static HRESULT WINAPI handler_storage_saved(IPersistStorage *self,IStorage *storage) {
    DefaultHandler *handler=HANDLER_OWNER(self,persist);
    IPersistStorage *server=handler->server_storage;
    if(server){
        IPersistStorage_AddRef(server);
        const HRESULT hr=IPersistStorage_SaveCompleted(server,storage);
        IPersistStorage_Release(server);
        if(FAILED(hr))return hr;
    }
    if(storage || handler->cache->storage)handler->loaded=TRUE;
    handler->source.dirty=FALSE;
    return storage_saved(&handler->cache->persist,storage);
}
static HRESULT WINAPI handler_hands_off(IPersistStorage *self) {
    DefaultHandler *handler=HANDLER_OWNER(self,persist);
    HRESULT hr=ensure_presentations(handler->cache);
    if(FAILED(hr))return hr;
    IPersistStorage *server=handler->server_storage;
    if(server){
        IPersistStorage_AddRef(server);
        hr=IPersistStorage_HandsOffStorage(server);
        IPersistStorage_Release(server);
    }
    if(SUCCEEDED(hr))set_storage(handler->cache,NULL);
    return hr;
}

static HRESULT WINAPI handler_running_class(IRunnableObject *self,CLSID *out) {
    return handler_class(HANDLER_OWNER(self,runnable),out);
}
static HRESULT WINAPI handler_run(IRunnableObject *self,IBindCtx *context) {
    return handler_start_bound(HANDLER_OWNER(self,runnable),context,0,FALSE);
}
static BOOL WINAPI handler_running(IRunnableObject *self) {
    const DefaultHandler *handler=HANDLER_OWNER(self,runnable);
    return handler->server && !handler->starting;
}
static HRESULT WINAPI handler_lock(IRunnableObject *self,BOOL lock,BOOL last_closes) {
    DefaultHandler *handler=HANDLER_OWNER(self,runnable);
    if(!handler->server)return OLE_E_NOTRUNNING;
    const DWORD old=handler->running_locks;
    if((lock && old==MAXDWORD) || (!lock && !old))return E_UNEXPECTED;
    handler->running_locks=lock?old+1:old-1;
    if(!lock && !handler->running_locks && last_closes){
        const HRESULT hr=handler_close(&handler->object,OLECLOSE_SAVEIFDIRTY);
        if(FAILED(hr))handler->running_locks=old;
        return hr;
    }
    return S_OK;
}
static HRESULT WINAPI handler_contained(IRunnableObject *self,BOOL contained) {
    DefaultHandler *handler=HANDLER_OWNER(self,runnable);
    const HRESULT hr=handler->server && !handler->source.enabled?OleSetContainedObject((IUnknown *)handler->server,contained):S_OK;
    if(SUCCEEDED(hr))handler->contained=contained;
    return hr;
}

static BOOL handler_embedded_format(CLIPFORMAT format) {
    return format && (format==RegisterClipboardFormatW(L"Embedded Object") ||
                      format==RegisterClipboardFormatW(L"Embed Source"));
}
static HRESULT handler_query_embedding(DefaultHandler *handler,const FORMATETC *format) {
    if(!handler_embedded_format(format->cfFormat))return DV_E_FORMATETC;
    if(format->lindex!=-1)return DV_E_LINDEX;
    if(format->ptd)return DV_E_DVTARGETDEVICE;
    if(format->dwAspect!=DVASPECT_CONTENT)return DV_E_DVASPECT;
    if(!(format->tymed&TYMED_ISTORAGE))return DV_E_TYMED;
    return handler->cache->storage?S_OK:OLE_E_BLANK;
}
static HRESULT handler_export_storage(DefaultHandler *handler,IStorage *storage) {
    IStorage *original=handler->cache->storage;
    if(!original)return OLE_E_NOSTORAGE;
    if(!storage || original==storage)return STG_E_INVALIDPARAMETER;
    HRESULT hr=IStorage_CopyTo(original,0,NULL,NULL,storage);
    if(SUCCEEDED(hr))hr=WriteClassStg(storage,&handler->clsid);
    if(SUCCEEDED(hr))hr=save_presentations(handler->cache,storage);
    if(SUCCEEDED(hr) && handler->source.enabled)hr=link_write_storage(handler,storage);
    return hr;
}
static HRESULT WINAPI handler_data_get(IDataObject *self,FORMATETC *format,STGMEDIUM *medium) {
    if(!format || !medium)return E_POINTER;
    DefaultHandler *handler=HANDLER_OWNER(self,data);
    if(link_source_format(handler,format->cfFormat)){
        memset(medium,0,sizeof *medium);
        HRESULT hr=link_check_format(handler,format);
        IStream *stream=NULL;
        if(SUCCEEDED(hr))hr=CreateStreamOnHGlobal(NULL,TRUE,&stream);
        if(SUCCEEDED(hr))hr=link_clipboard_stream(handler,stream);
        if(FAILED(hr)){if(stream)IStream_Release(stream);return hr;}
        *medium=(STGMEDIUM){.tymed=TYMED_ISTREAM,.pstm=stream};
        return S_OK;
    }
    HRESULT hr=data_get(&handler->cache->data,format,medium);
    if(SUCCEEDED(hr))return hr;
    IDataObject *source=handler->server_data;
    if(source && !(handler->source.enabled && handler_embedded_format(format->cfFormat))){
        IDataObject_AddRef(source);
        hr=IDataObject_GetData(source,format,medium);
        IDataObject_Release(source);
        if(hr!=DV_E_FORMATETC && hr!=E_NOTIMPL && hr!=OLE_E_BLANK)return hr;
    }
    if(!handler_embedded_format(format->cfFormat))return hr;
    hr=handler_query_embedding(handler,format);
    if(FAILED(hr))return hr;
    ILockBytes *bytes=NULL;
    IStorage *storage=NULL;
    hr=CreateILockBytesOnHGlobal(NULL,TRUE,&bytes);
    if(SUCCEEDED(hr)){
        hr=StgCreateDocfileOnILockBytes(bytes,STGM_CREATE|STGM_READWRITE|STGM_SHARE_EXCLUSIVE,0,&storage);
        ILockBytes_Release(bytes);
    }
    if(SUCCEEDED(hr))hr=handler_export_storage(handler,storage);
    if(SUCCEEDED(hr))hr=IStorage_Commit(storage,STGC_DEFAULT);
    if(FAILED(hr)){if(storage)IStorage_Release(storage);return hr;}
    *medium=(STGMEDIUM){.tymed=TYMED_ISTORAGE,.pstg=storage};
    return S_OK;
}
static HRESULT WINAPI handler_data_here(IDataObject *self,FORMATETC *format,STGMEDIUM *medium) {
    if(!format || !medium)return E_POINTER;
    DefaultHandler *handler=HANDLER_OWNER(self,data);
    if(link_source_format(handler,format->cfFormat)){
        const HRESULT hr=link_check_format(handler,format);
        if(FAILED(hr))return hr;
        if(medium->tymed!=TYMED_ISTREAM || !medium->pstm)return DV_E_TYMED;
        return link_clipboard_stream(handler,medium->pstm);
    }
    IDataObject *source=handler->server_data;
    if(source && !(handler->source.enabled && handler_embedded_format(format->cfFormat))){
        IDataObject_AddRef(source);
        const HRESULT hr=IDataObject_GetDataHere(source,format,medium);
        IDataObject_Release(source);
        if(hr!=DV_E_FORMATETC && hr!=E_NOTIMPL && hr!=OLE_E_BLANK)return hr;
    }
    const HRESULT hr=handler_query_embedding(handler,format);
    if(FAILED(hr))return hr;
    if(medium->tymed!=TYMED_ISTORAGE || !medium->pstg)return DV_E_TYMED;
    return handler_export_storage(handler,medium->pstg);
}
static HRESULT WINAPI handler_data_format(IDataObject *self,FORMATETC *format) {
    if(!format)return E_POINTER;
    DefaultHandler *handler=HANDLER_OWNER(self,data);
    if(link_source_format(handler,format->cfFormat))return link_check_format(handler,format);
    const HRESULT cached=data_query_format(&handler->cache->data,format);
    if(SUCCEEDED(cached))return cached;
    if(handler_embedded_format(format->cfFormat) && handler->cache->storage)
        return handler_query_embedding(handler,format);
    IDataObject *source=handler->server_data;
    if(!source)return cached;
    IDataObject_AddRef(source);
    const HRESULT hr=IDataObject_QueryGetData(source,format);
    IDataObject_Release(source);
    return hr;
}
static HRESULT WINAPI handler_data_canonical(IDataObject *self,FORMATETC *format,FORMATETC *out) {
    if(!format || !out)return E_POINTER;
    DefaultHandler *handler=HANDLER_OWNER(self,data);
    if(link_source_format(handler,format->cfFormat)){
        const HRESULT valid=link_check_format(handler,format);
        if(FAILED(valid))return valid;
        *out=*format;out->ptd=NULL;return DATA_S_SAMEFORMATETC;
    }
    if(SUCCEEDED(data_query_format(&handler->cache->data,format)))return data_canonical(&handler->cache->data,format,out);
    IDataObject *source=handler->server_data;
    if(source){
        IDataObject_AddRef(source);
        const HRESULT hr=IDataObject_GetCanonicalFormatEtc(source,format,out);
        IDataObject_Release(source);
        return hr;
    }
    const HRESULT hr=handler_query_embedding(handler,format);
    if(FAILED(hr))return hr;
    *out=*format;out->ptd=NULL;
    return DATA_S_SAMEFORMATETC;
}
static HRESULT WINAPI handler_data_set(IDataObject *self,FORMATETC *format,STGMEDIUM *medium,BOOL transfer) {
    if(!format || !medium)return E_POINTER;
    DefaultHandler *handler=HANDLER_OWNER(self,data);
    const HRESULT valid=cache_format(format,FALSE);
    if(SUCCEEDED(valid) && handler->cache->presentations[presentation_index(format->dwAspect,format->cfFormat)].connection)
        return cache_store(handler->cache,format,medium,transfer);
    IDataObject *source=handler->server_data;
    if(!source)return SUCCEEDED(valid)?OLE_E_BLANK:valid;
    IDataObject_AddRef(source);
    const HRESULT hr=IDataObject_SetData(source,format,medium,transfer);
    IDataObject_Release(source);
    return hr;
}
static HRESULT WINAPI handler_data_enum(IDataObject *self,DWORD direction,IEnumFORMATETC **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    DefaultHandler *handler=HANDLER_OWNER(self,data);
    IDataObject *source=handler->server_data;
    if(source && !(handler->source.enabled && direction==DATADIR_GET)){
        IDataObject_AddRef(source);
        const HRESULT hr=IDataObject_EnumFormatEtc(source,direction,out);
        IDataObject_Release(source);
        if(hr!=E_NOTIMPL)return hr;
    }
    HRESULT hr=OleRegEnumFormatEtc(&handler->clsid,direction,out);
    if(SUCCEEDED(hr))return hr;
    if(direction!=DATADIR_GET || !handler->cache->storage)return data_formats(&handler->cache->data,direction,out);
    hr=ensure_presentations(handler->cache);
    if(FAILED(hr))return hr;
    FORMATETC formats[presentation_slots+3];
    const CLIPFORMAT embedded=(CLIPFORMAT)RegisterClipboardFormatW(L"Embedded Object"),
                     source_format=(CLIPFORMAT)RegisterClipboardFormatW(L"Embed Source");
    if(!embedded || !source_format)return file_error();
    formats[0]=(FORMATETC){embedded,NULL,DVASPECT_CONTENT,-1,TYMED_ISTORAGE};
    formats[1]=(FORMATETC){source_format,NULL,DVASPECT_CONTENT,-1,TYMED_ISTORAGE};
    unsigned count=2;
    if(handler->source.enabled && handler->source.absolute){
        const CLIPFORMAT link=(CLIPFORMAT)RegisterClipboardFormatW(L"Link Source");
        if(!link)return file_error();
        formats[count++]=(FORMATETC){link,NULL,DVASPECT_CONTENT,-1,TYMED_ISTREAM};
    }
    for(unsigned i=0;i<presentation_slots;++i)
        if(handler->cache->presentations[i].picture.data)formats[count++]=presentation_format(i);
    return SHCreateStdEnumFmtEtc(count,formats,out);
}
static HRESULT WINAPI handler_data_advise(IDataObject *self,FORMATETC *format,DWORD flags,IAdviseSink *sink,DWORD *cookie) {
    if(!format || !sink || !cookie)return E_POINTER;
    Package *cache=HANDLER_OWNER(self,data)->cache;
    if(!cache->data_advises){
        const HRESULT hr=CreateDataAdviseHolder(&cache->data_advises);
        if(FAILED(hr))return hr;
    }
    return IDataAdviseHolder_Advise(cache->data_advises,self,format,flags,sink,cookie);
}
static HRESULT WINAPI handler_data_unadvise(IDataObject *self,DWORD cookie) {
    return data_unadvise(&HANDLER_OWNER(self,data)->cache->data,cookie);
}
static HRESULT WINAPI handler_data_enum_advise(IDataObject *self,IEnumSTATDATA **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    Package *cache=HANDLER_OWNER(self,data)->cache;
    return cache->data_advises?IDataAdviseHolder_EnumAdvise(cache->data_advises,out):OLE_E_ADVISENOTSUPPORTED;
}

static IOleObjectVtbl handler_object_methods={handler_object_query,handler_object_retain,handler_object_release,
    handler_site,handler_get_site,handler_names,handler_close,handler_moniker_set,handler_moniker_get,handler_init_data,
    handler_clipboard,handler_verb,handler_verbs,handler_update,handler_current,handler_user_class,handler_type,
    handler_extent_set,handler_extent_get,handler_object_advise,handler_object_unadvise,handler_enum_advise,handler_misc,handler_colors};
static IPersistStorageVtbl handler_storage_methods={handler_storage_query,handler_storage_retain,handler_storage_release,
    handler_persist_class,handler_dirty,handler_storage_init,handler_storage_load,handler_storage_save,handler_storage_saved,handler_hands_off};
static IRunnableObjectVtbl handler_runnable_methods={handler_runnable_query,handler_runnable_retain,handler_runnable_release,
    handler_running_class,handler_run,handler_running,handler_lock,handler_contained};
static IDataObjectVtbl handler_data_methods={handler_data_query,handler_data_retain,handler_data_release,handler_data_get,
    handler_data_here,handler_data_format,handler_data_canonical,handler_data_set,handler_data_enum,handler_data_advise,
    handler_data_unadvise,handler_data_enum_advise};

#include "guest_ole_link.inc"

static HRESULT handler_create(IUnknown *outer,REFCLSID clsid,DWORD flags,IClassFactory *factory,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!clsid || !iid || (flags&~(EMBDHLP_INPROC_SERVER|EMBDHLP_DELAYCREATE)) ||
       ((flags&EMBDHLP_INPROC_SERVER) && !factory) ||
       ((flags&EMBDHLP_DELAYCREATE) && !(flags&EMBDHLP_INPROC_SERVER)))return E_INVALIDARG;
    if(outer && !IsEqualIID(iid,&IID_IUnknown))return CLASS_E_NOAGGREGATION;
    DefaultHandler *handler=allocate(sizeof(*handler));
    if(!handler)return E_OUTOFMEMORY;
    handler->inner.lpVtbl=&handler_inner_methods;
    handler->object.lpVtbl=&handler_object_methods;
    handler->data.lpVtbl=&handler_data_methods;
    handler->persist.lpVtbl=&handler_storage_methods;
    handler->runnable.lpVtbl=&handler_runnable_methods;
    handler->link.lpVtbl=&handler_link_methods;
    handler->source.enabled=IsEqualCLSID(clsid,&ole_link_class);
    handler->source.options=OLEUPDATE_ALWAYS;
    handler->outer=outer;handler->clsid=*clsid;handler->refs=1;
    InterlockedIncrement(&objects);
    IUnknown *cache=NULL;
    HRESULT hr=create_package(handler_controller(handler),clsid,&IID_IUnknown,(void **)&cache,DATA_CACHE);
    if(SUCCEEDED(hr)){
        handler->cache=OWNER(cache,inner);
        handler->events=allocate(sizeof(*handler->events));
        if(!handler->events)hr=E_OUTOFMEMORY;
        else{
            handler->events->iface.lpVtbl=&handler_events_methods;
            handler->events->owner=handler;handler->events->refs=1;
            InterlockedIncrement(&objects);
        }
    }
    if(SUCCEEDED(hr) && factory){
        IClassFactory_AddRef(factory);
        handler->factory=factory;
        if(!(flags&EMBDHLP_DELAYCREATE))hr=handler_start(handler);
    }
    if(SUCCEEDED(hr))hr=handler_query(&handler->inner,iid,out);
    handler_release(&handler->inner);
    return hr;
}

static HRESULT WINAPI link_factory_create(IClassFactory *self,IUnknown *outer,REFIID iid,void **out) {
    (void)self;
    return handler_create(outer,&ole_link_class,0,NULL,iid,out);
}
static IClassFactoryVtbl link_factory_methods={factory_query,factory_retain,factory_release,link_factory_create,factory_lock};
static IClassFactory link_factory={&link_factory_methods};

#undef HANDLER_OWNER
