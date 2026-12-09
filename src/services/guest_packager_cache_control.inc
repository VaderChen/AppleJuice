// OnRun 借用呼叫端維持的 IDataObject。獨立的通知接收者在解除登錄前先切斷回到快取的參照。
struct CacheLink {
    IAdviseSink sink;
    LONG refs;
    Package *owner;
    DWORD source_cookie,connection;
    unsigned index;
    BOOL only_once,delivered;
};

static ULONG WINAPI cache_link_retain(IAdviseSink *self) {
    return (ULONG)InterlockedIncrement(&((CacheLink *)self)->refs);
}
static ULONG WINAPI cache_link_release(IAdviseSink *self) {
    const ULONG refs=(ULONG)InterlockedDecrement(&((CacheLink *)self)->refs);
    if(!refs){deallocate(self);InterlockedDecrement(&objects);}
    return refs;
}
static HRESULT WINAPI cache_link_query(IAdviseSink *self,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if(!IsEqualIID(iid,&IID_IUnknown) && !IsEqualIID(iid,&IID_IAdviseSink))return E_NOINTERFACE;
    *out=self;
    cache_link_retain(self);
    return S_OK;
}
static void WINAPI cache_link_data(IAdviseSink *self,FORMATETC *format,STGMEDIUM *medium) {
    CacheLink *link=(CacheLink *)self;
    Package *package=link->owner;
    if(!package || !format || !medium || !image_aspect(format->dwAspect) ||
       presentation_index(format->dwAspect,format->cfFormat)!=link->index)return;
    if(package->presentations[link->index].connection!=link->connection)return;
    const unsigned bit=1U<<link->index;
    if(package->updating_cache&bit)return;
    if(link->only_once){
        if(link->delivered)return;
        link->delivered=TRUE;
    }
    retain(package);
    package->updating_cache|=bit;
    (void)cache_store(package,format,medium,FALSE);
    package->updating_cache&=~bit;
    release(package);
}
static void WINAPI cache_link_view(IAdviseSink *self,DWORD aspect,LONG index) {(void)self;(void)aspect;(void)index;}
static void WINAPI cache_link_renamed(IAdviseSink *self,IMoniker *moniker) {(void)self;(void)moniker;}
static void WINAPI cache_link_event(IAdviseSink *self) {(void)self;}
static IAdviseSinkVtbl cache_link_methods={cache_link_query,cache_link_retain,cache_link_release,cache_link_data,
    cache_link_view,cache_link_renamed,cache_link_event,cache_link_event};

static void disconnect_cache_link(CacheLink *link,IDataObject *source) {
    if(!link)return;
    link->owner=NULL;
    if(source && link->source_cookie && !link->delivered)IDataObject_DUnadvise(source,link->source_cookie);
    cache_link_release(&link->sink);
}

static void disconnect_running_cache(Package *package) {
    IDataObject *source=package->running_source;
    package->running_source=NULL;
    if(source==&package->data)source=NULL;
    CacheLink *links[presentation_slots];
    memcpy(links,package->cache_links,sizeof links);
    memset(package->cache_links,0,sizeof package->cache_links);
    // 先在兩筆連線都撤除弱參照，再呼叫客體，避免 DUnadvise 重入後仍更新另一筆。
    for(unsigned i=0;i<presentation_slots;++i)if(links[i])links[i]->owner=NULL;
    if(source)IDataObject_AddRef(source);
    for(unsigned i=0;i<presentation_slots;++i)disconnect_cache_link(links[i],source);
    if(source)IDataObject_Release(source);
}

static HRESULT refresh_cache_link(Package *package,unsigned index) {
    IDataObject *source=package->running_source;
    if(!source || source==&package->data)return S_OK;
    IDataObject_AddRef(source);
    CacheLink *old=package->cache_links[index];
    package->cache_links[index]=NULL;
    disconnect_cache_link(old,source);
    const CacheEntry *entry=&package->presentations[index];
    const DWORD flags=entry->flags;
    if(package->running_source!=source || package->cache_links[index] || !entry->connection ||
       (flags&(ADVF_NODATA|ADVFCACHE_ONSAVE))){
        IDataObject_Release(source);
        return S_OK;
    }
    CacheLink *link=allocate(sizeof(*link));
    if(!link){IDataObject_Release(source);return E_OUTOFMEMORY;}
    link->sink.lpVtbl=&cache_link_methods;
    link->refs=2; // 此函式與快取各持一份，容許 DAdvise 同步通知時取消連線。
    link->owner=package;
    link->connection=entry->connection;
    link->index=index;
    link->only_once=(flags&ADVF_ONLYONCE)!=0;
    InterlockedIncrement(&objects);
    package->cache_links[index]=link;
    FORMATETC format=presentation_format(index);
    DWORD cookie=0;
    const DWORD advise_flags=flags&(ADVF_PRIMEFIRST|ADVF_ONLYONCE);
    HRESULT hr=IDataObject_DAdvise(source,&format,advise_flags,&link->sink,&cookie);
    if(package->cache_links[index]==link && format.cfFormat==CF_DIB &&
       (hr==DV_E_FORMATETC || hr==DV_E_CLIPFORMAT || hr==DV_E_TYMED)){
        format.cfFormat=CF_BITMAP;format.tymed=TYMED_GDI;cookie=0;
        hr=IDataObject_DAdvise(source,&format,advise_flags,&link->sink,&cookie);
    }
    if(package->cache_links[index]==link){
        if(SUCCEEDED(hr))link->source_cookie=cookie;
        else{
            package->cache_links[index]=NULL;
            disconnect_cache_link(link,source);
        }
    }else if(SUCCEEDED(hr) && cookie && !link->delivered)IDataObject_DUnadvise(source,cookie);
    cache_link_release(&link->sink);
    IDataObject_Release(source);
    // 未提供推播的來源仍可經 UpdateCache 明確讀取。
    if(hr==OLE_E_ADVISENOTSUPPORTED || hr==DV_E_FORMATETC || hr==DV_E_CLIPFORMAT || hr==DV_E_TYMED)return S_OK;
    return hr;
}

static HRESULT WINAPI cache_on_run(IOleCacheControl *self,IDataObject *source) {
    if(!source)return E_INVALIDARG;
    Package *package=OWNER(self,cache_control);
    if(package->cache_transition)return E_UNEXPECTED;
    if(package->running_source==source)return S_OK;
    package->cache_transition=TRUE;
    disconnect_running_cache(package);
    package->running_source=source;
    HRESULT hr=S_OK;
    for(unsigned index=0;index<presentation_slots && SUCCEEDED(hr);++index)hr=refresh_cache_link(package,index);
    if(FAILED(hr))disconnect_running_cache(package);
    package->cache_transition=FALSE;
    return hr;
}

static HRESULT refresh_cache_for_save(Package *package) {
    if(!package->running_source || package->running_source==&package->data)return S_OK;
    const HRESULT hr=update_presentations(package,package->running_source,UPDFCACHE_ONSAVECACHE);
    return hr==CACHE_E_NOCACHE_UPDATED || hr==OLE_E_NOTRUNNING?S_OK:hr;
}

static HRESULT WINAPI cache_on_stop(IOleCacheControl *self) {
    Package *package=OWNER(self,cache_control);
    if(package->cache_transition)return E_UNEXPECTED;
    if(!package->running_source)return S_OK;
    package->cache_transition=TRUE;
    HRESULT hr=S_OK;
    if(package->running_source!=&package->data){
        hr=update_presentations(package,package->running_source,UPDFCACHE_ONSTOPCACHE);
        if(hr==CACHE_E_NOCACHE_UPDATED || hr==OLE_E_NOTRUNNING)hr=S_OK;
    }
    disconnect_running_cache(package);
    package->cache_transition=FALSE;
    return hr;
}

static HRESULT WINAPI cache_update(IOleCache2 *self,IDataObject *source,DWORD flags,void *reserved) {
    if(reserved)return E_INVALIDARG;
    Package *package=OWNER(self,cache);
    return update_presentations(package,source?source:package->running_source,flags);
}

static HRESULT WINAPI cache_discard(IOleCache2 *self,DWORD options) {
    if(options!=DISCARDCACHE_SAVEIFDIRTY && options!=DISCARDCACHE_NOSAVE)return E_INVALIDARG;
    Package *package=OWNER(self,cache);
    const BOOL changed=package->cache_dirty;
    if(changed && options==DISCARDCACHE_SAVEIFDIRTY){
        if(!package->storage)return OLE_E_NOSTORAGE;
        HRESULT hr=save_presentations(package,package->storage);
        if(SUCCEEDED(hr))hr=IStorage_Commit(package->storage,STGC_DEFAULT);
        if(FAILED(hr))return hr;
    }
    unsigned affected=0;
    for(unsigned index=0;index<presentation_slots;++index){
        CacheEntry *entry=&package->presentations[index];
        if(entry->picture.data)affected|=1U<<aspect_index(presentation_aspect(index));
        clear_picture(&entry->picture);
        entry->evicted=entry->connection && package->storage;
    }
    package->cache_dirty=FALSE;
    if(changed && options==DISCARDCACHE_NOSAVE){
        for(unsigned index=0;index<presentation_aspects;++index)
            if(affected&(1U<<index))notify_cache_change(package,presentation_aspect(index));
    }
    return S_OK;
}

static IOleCache2Vtbl cache_methods={cache_query,cache_retain,cache_release,cache_add,cache_remove,
    cache_enumerate,cache_init,cache_set,cache_update,cache_discard};
static IOleCacheControlVtbl cache_control_methods={cache_control_query,cache_control_retain,
    cache_control_release,cache_on_run,cache_on_stop};
