/* IPropertySetStorage 的讀取直接向來源查詢。尚未 Commit 的變更與單一記憶體儲存區共用值及快照的所有權規則。 */
typedef struct {
    IPropertyStore store;
    IPropertyStoreCapabilities capabilities;
    IPropertySetStorage *source;
    MemoryStore changes;
    LONG refs,committing;
    BOOL writable;
} PropertySetView;
typedef struct { PROPERTYKEY *keys; DWORD count,capacity; } PropertyKeys;
static const IID set_storage_iid={0x13a,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID capabilities_iid={0xc8e2d566,0x186e,0x4d49,{0xbf,0x41,0x69,9,0xea,0xd5,0x6a,0xcc}};

static HRESULT change_key(PropertyKeys *keys,REFPROPERTYKEY key,BOOL add)
{
    DWORD lo=0,hi=keys->count;
    while(lo<hi){
        DWORD mid=lo+(hi-lo)/2;
        if(property_order(&keys->keys[mid],key)<0)lo=mid+1;else hi=mid;
    }
    const BOOL found=lo<keys->count && !property_order(&keys->keys[lo],key);
    if(found==add)return S_OK;
    if(!add){
        for(DWORD i=lo+1;i<keys->count;++i)keys->keys[i-1]=keys->keys[i];
        --keys->count;return S_OK;
    }
    if(keys->count==keys->capacity){
        const DWORD capacity=keys->capacity>MAXDWORD/2?MAXDWORD:keys->capacity?2*keys->capacity:16;
        size_t bytes;
        if(capacity==keys->count || __builtin_mul_overflow((size_t)capacity,sizeof(PROPERTYKEY),&bytes))return E_OUTOFMEMORY;
        PROPERTYKEY *grown=CoTaskMemRealloc(keys->keys,bytes);
        if(!grown)return E_OUTOFMEMORY;
        keys->keys=grown;keys->capacity=capacity;
    }
    for(DWORD i=keys->count;i>lo;--i)keys->keys[i]=keys->keys[i-1];
    keys->keys[lo]=*key;++keys->count;return S_OK;
}
static HRESULT collect_set_keys(IPropertySetStorage *source,REFFMTID fmtid,PropertyKeys *keys)
{
    IPropertyStorage *set=NULL;IEnumSTATPROPSTG *props=NULL;
    HRESULT hr=IPropertySetStorage_Open(source,fmtid,STGM_READ|STGM_SHARE_EXCLUSIVE,&set);
    if(FAILED(hr))return hr;
    hr=IPropertyStorage_Enum(set,&props);
    while(hr==S_OK){
        STATPROPSTG stat={0};ULONG got=0;
        hr=IEnumSTATPROPSTG_Next(props,1,&stat,&got);
        CoTaskMemFree(stat.lpwstrName);
        if(FAILED(hr) || !got)break;
        PROPERTYKEY key={*fmtid,stat.propid};
        hr=change_key(keys,&key,TRUE);
    }
    if(props)IEnumSTATPROPSTG_Release(props);
    IPropertyStorage_Release(set);return SUCCEEDED(hr)?S_OK:hr;
}
static HRESULT collect_keys(PropertySetView *view,PropertyKeys *keys)
{
    MemoryList *pending=snapshot(&view->changes);
    IEnumSTATPROPSETSTG *sets=NULL;
    HRESULT hr=IPropertySetStorage_Enum(view->source,&sets);
    while(hr==S_OK){
        STATPROPSETSTG stat;ULONG got=0;
        hr=IEnumSTATPROPSETSTG_Next(sets,1,&stat,&got);
        if(FAILED(hr) || !got)break;
        hr=collect_set_keys(view->source,&stat.fmtid,keys);
    }
    if(sets)IEnumSTATPROPSETSTG_Release(sets);
    if(SUCCEEDED(hr)){
        hr=S_OK;
        for(DWORD i=0;pending && i<pending->count && SUCCEEDED(hr);++i){
            const MemoryEntry *entry=pending->cells[i].entry;
            hr=change_key(keys,&entry->key,entry->value.vt!=VT_EMPTY);
        }
    }
    release_list(pending);return hr;
}
static HRESULT query_set_view(PropertySetView *view,REFIID iid,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!iid)return E_POINTER;
    if(same_guid(iid,&id_unknown) || same_guid(iid,&id_store))*out=&view->store;
    else if(same_guid(iid,&capabilities_iid))*out=&view->capabilities;
    else return E_NOINTERFACE;
    InterlockedIncrement(&view->refs);return S_OK;
}
static ULONG release_set_view(PropertySetView *view)
{
    const ULONG refs=InterlockedDecrement(&view->refs);
    if(!refs){release_list(view->changes.list);IPropertySetStorage_Release(view->source);CoTaskMemFree(view);}
    return refs;
}
#define SET_VIEW_IDENTITY(Type,member) \
    static HRESULT WINAPI setview_##member##_query(Type *p,REFIID id,void **out){return query_set_view(CONTAINING_RECORD(p,PropertySetView,member),id,out);} \
    static ULONG WINAPI setview_##member##_add(Type *p){return InterlockedIncrement(&CONTAINING_RECORD(p,PropertySetView,member)->refs);} \
    static ULONG WINAPI setview_##member##_release(Type *p){return release_set_view(CONTAINING_RECORD(p,PropertySetView,member));}
SET_VIEW_IDENTITY(IPropertyStore,store)
SET_VIEW_IDENTITY(IPropertyStoreCapabilities,capabilities)
#undef SET_VIEW_IDENTITY
static HRESULT WINAPI setview_count(IPropertyStore *p,DWORD *out)
{
    if(!out)return E_POINTER;
    *out=0;PropertyKeys keys={0};
    HRESULT hr=collect_keys(CONTAINING_RECORD(p,PropertySetView,store),&keys);
    if(SUCCEEDED(hr))*out=keys.count;
    CoTaskMemFree(keys.keys);return hr;
}
static HRESULT WINAPI setview_at(IPropertyStore *p,DWORD index,PROPERTYKEY *out)
{
    if(!out)return E_POINTER;
    PropertyKeys keys={0};HRESULT hr=collect_keys(CONTAINING_RECORD(p,PropertySetView,store),&keys);
    if(SUCCEEDED(hr)){if(index<keys.count)*out=keys.keys[index];else hr=E_INVALIDARG;}
    CoTaskMemFree(keys.keys);return hr;
}
static HRESULT WINAPI setview_get(IPropertyStore *p,REFPROPERTYKEY key,PROPVARIANT *out)
{
    if(!out)return E_POINTER;
    PropertySetView *view=CONTAINING_RECORD(p,PropertySetView,store);
    PSC_STATE state;
    HRESULT hr=get_entry(&view->changes,key,NULL,out,&state);
    if(FAILED(hr) || state==PSC_DIRTY)return hr;
    IPropertyStorage *set=NULL;
    hr=IPropertySetStorage_Open(view->source,&key->fmtid,STGM_READ|STGM_SHARE_EXCLUSIVE,&set);
    if(hr==STG_E_FILENOTFOUND)return S_OK;
    if(FAILED(hr))return hr;
    PROPSPEC spec={.ulKind=PRSPEC_PROPID,.propid=key->pid};
    hr=IPropertyStorage_ReadMultiple(set,1,&spec,out);
    IPropertyStorage_Release(set);return hr==S_FALSE?S_OK:hr;
}
static HRESULT WINAPI setview_set(IPropertyStore *p,REFPROPERTYKEY key,REFPROPVARIANT value)
{
    if(!key || !value)return E_POINTER;
    PropertySetView *view=CONTAINING_RECORD(p,PropertySetView,store);
    if(!view->writable)return STG_E_ACCESSDENIED;
    return set_entry(&view->changes,key,NULL,value,PSC_DIRTY,TRUE);
}
static HRESULT write_set(IPropertySetStorage *source,const MemoryList *pending,DWORD first,DWORD end)
{
    const DWORD mode=STGM_READWRITE|STGM_SHARE_EXCLUSIVE;
    const FMTID *fmtid=&pending->cells[first].entry->key.fmtid;
    IPropertyStorage *set=NULL;
    HRESULT hr=IPropertySetStorage_Open(source,fmtid,mode,&set);
    if(hr==STG_E_FILENOTFOUND){
        DWORD i=first;
        while(i<end && pending->cells[i].entry->value.vt==VT_EMPTY)++i;
        if(i==end)return S_OK;
        hr=IPropertySetStorage_Create(source,fmtid,NULL,PROPSETFLAG_DEFAULT,mode,&set);
        if(hr==STG_E_FILEALREADYEXISTS)hr=IPropertySetStorage_Open(source,fmtid,mode,&set);
    }
    if(FAILED(hr))return hr;
    for(DWORD i=first;i<end && SUCCEEDED(hr);++i){
        const MemoryEntry *entry=pending->cells[i].entry;
        PROPSPEC spec={.ulKind=PRSPEC_PROPID,.propid=entry->key.pid};
        hr=entry->value.vt==VT_EMPTY?IPropertyStorage_DeleteMultiple(set,1,&spec):
            IPropertyStorage_WriteMultiple(set,1,&spec,&entry->value,PID_FIRST_USABLE);
    }
    if(SUCCEEDED(hr))hr=IPropertyStorage_Commit(set,STGC_DEFAULT);
    IPropertyStorage_Release(set);return hr;
}
static HRESULT forget_committed(MemoryStore *changes,MemoryList *written)
{
    /* 寫入來源時可重入 SetValue。只清除仍是本次快照同一份值的項目。 */
    for(;;){
        MemoryList *current=snapshot(changes),*next=NULL;
        if(current && current!=written){
            next=new_list(current->count);
            if(!next){release_list(current);return E_OUTOFMEMORY;}
            for(DWORD i=0;i<current->count;++i){
                const MemoryCell cell=current->cells[i];DWORD at;
                if(!locate(written,&cell.entry->key,NULL,&at) || written->cells[at].entry!=cell.entry)
                    append_cell(next,cell.entry,cell.state);
            }
        }
        AcquireSRWLockExclusive(&changes->lock);
        const BOOL same=changes->list==current;
        if(same)changes->list=next;
        ReleaseSRWLockExclusive(&changes->lock);
        if(same)release_list(current);else release_list(next);
        release_list(current);
        if(same)return S_OK;
    }
}
static HRESULT WINAPI setview_commit(IPropertyStore *p)
{
    PropertySetView *view=CONTAINING_RECORD(p,PropertySetView,store);
    if(!view->writable)return STG_E_ACCESSDENIED;
    if(InterlockedCompareExchange(&view->committing,1,0))return STG_E_INUSE;
    MemoryList *pending=snapshot(&view->changes);HRESULT hr=S_OK;
    for(DWORD first=0;pending && first<pending->count && SUCCEEDED(hr);){
        DWORD end=first+1;
        const GUID *fmtid=&pending->cells[first].entry->key.fmtid;
        while(end<pending->count && same_guid(fmtid,&pending->cells[end].entry->key.fmtid))++end;
        hr=write_set(view->source,pending,first,end);first=end;
    }
    if(SUCCEEDED(hr) && pending)hr=forget_committed(&view->changes,pending);
    release_list(pending);InterlockedExchange(&view->committing,0);return hr;
}
static HRESULT WINAPI setview_writable(IPropertyStoreCapabilities *p,REFPROPERTYKEY key)
{
    if(!key)return E_POINTER;
    return CONTAINING_RECORD(p,PropertySetView,capabilities)->writable?S_OK:S_FALSE;
}
static const IPropertyStoreVtbl setview_methods={setview_store_query,setview_store_add,setview_store_release,
    setview_count,setview_at,setview_get,setview_set,setview_commit};
static const IPropertyStoreCapabilitiesVtbl setview_cap_methods={setview_capabilities_query,
    setview_capabilities_add,setview_capabilities_release,setview_writable};
__declspec(dllexport) HRESULT WINAPI GuestPSCreatePropertyStoreFromPropertySetStorage(
        IPropertySetStorage *source,DWORD mode,REFIID iid,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!iid || !source)return E_POINTER;
    PropertySetView *view=CoTaskMemAlloc(sizeof *view);
    if(!view)return E_OUTOFMEMORY;
    /* 此 Property System 工廠的 STGM_READ 使用延遲寫回；其他模式拒絕 SetValue 和 Commit。 */
    *view=(PropertySetView){.store={&setview_methods},.capabilities={&setview_cap_methods},
                            .source=source,.refs=1,.writable=mode==STGM_READ};
    IPropertySetStorage_AddRef(source);
    HRESULT hr=query_set_view(view,iid,out);release_set_view(view);return hr;
}
__declspec(dllexport) HRESULT WINAPI GuestPSCreatePropertyStoreFromObject(
        IUnknown *source,DWORD mode,REFIID iid,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!source || !iid)return E_POINTER;
    IPropertyStore *store=NULL;
    HRESULT hr=IUnknown_QueryInterface(source,&id_store,(void **)&store);
    if(SUCCEEDED(hr)){
        hr=IPropertyStore_QueryInterface(store,iid,out);IPropertyStore_Release(store);return hr;
    }
    if(hr!=E_NOINTERFACE)return hr;
    IPropertySetStorage *sets=NULL;
    hr=IUnknown_QueryInterface(source,&set_storage_iid,(void **)&sets);
    if(SUCCEEDED(hr)){
        hr=GuestPSCreatePropertyStoreFromPropertySetStorage(sets,mode,iid,out);
        IPropertySetStorage_Release(sets);
    }
    return hr;
}
