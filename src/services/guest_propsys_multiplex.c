/* 多重屬性儲存區以客體的 COM ABI 呼叫各來源，允許應用程式實作儲存區及延遲工廠。 */
#define COBJMACROS
#define CONST_VTABLE
#define _PROPSYS_
#include <windows.h>
#include <propsys.h>
#include <shobjidl.h>
#include <stddef.h>
#include <stdint.h>

static const IID unknown_id={0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID store_id={0x886d8eeb,0x8cf2,0x4446,{0x8d,2,0xcd,0xba,0x1d,0xbd,0xcf,0x99}};
static const IID storage_id={0x13a,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID named_id={0x71604b0f,0x97b0,0x4764,{0x85,0x77,0x2f,0x13,0xe9,0x8a,0x14,0x22}};
static const IID provider_id={0xa6087428,0x3be3,0x4d73,{0xb3,8,0x7c,4,0xa5,0x40,0xbf,0x1a}};
static const FMTID doc_summary={0xd5cdd502,0x2e9c,0x101b,{0x93,0x97,8,0,0x2b,0x2c,0xf9,0xae}};
static const FMTID user_properties={0xd5cdd505,0x2e9c,0x101b,{0x93,0x97,8,0,0x2b,0x2c,0xf9,0xae}};
static const IID caps_id={0xc8e2d566,0x186e,0x4d49,{0xbf,0x41,0x69,9,0xea,0xd5,0x6a,0xcc}};

typedef struct {
    IPropertyStore *store;
    IPropertySetStorage *sets;
    DWORD id;
    BOOL opening;
} Source;
typedef struct {
    IPropertyStore store;
    INamedPropertyStore named;
    IObjectProvider provider;
    IPropertyStoreCapabilities caps;
    LONG refs;
    IDelayedPropertyStoreFactory *factory;
    GETPROPERTYSTOREFLAGS flags;
    DWORD count;
    Source sources[];
} Multiplex;
static BOOL same_guid(REFGUID a,REFGUID b){
    const BYTE *left=(const BYTE*)a,*right=(const BYTE*)b;
    for(size_t i=0;i<sizeof(GUID);++i)if(left[i]!=right[i])return FALSE;
    return TRUE;
}
static HRESULT query(Multiplex *m,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_POINTER;
    if(same_guid(iid,&unknown_id) || same_guid(iid,&store_id))*out=&m->store;
    else if(same_guid(iid,&named_id))*out=&m->named;
    else if(same_guid(iid,&caps_id))*out=&m->caps;
    else if(same_guid(iid,&provider_id))*out=&m->provider;
    else return E_NOINTERFACE;
    InterlockedIncrement(&m->refs);
    return S_OK;
}
static ULONG release(Multiplex *m){
    ULONG refs=InterlockedDecrement(&m->refs);
    if(!refs){
        for(DWORD i=0;i<m->count;++i){
            Source *s=&m->sources[i];
            if(s->store)IPropertyStore_Release(s->store);
            if(s->sets)IPropertySetStorage_Release(s->sets);
        }
        if(m->factory)IDelayedPropertyStoreFactory_Release(m->factory);
        CoTaskMemFree(m);
    }
    return refs;
}
#define OWNER(p,field) CONTAINING_RECORD(p,Multiplex,field)
#define IDENTITY(type,field) \
    static HRESULT WINAPI field##_query(type *p,REFIID id,void **out){return query(OWNER(p,field),id,out);} \
    static ULONG WINAPI field##_add(type *p){return InterlockedIncrement(&OWNER(p,field)->refs);} \
    static ULONG WINAPI field##_release(type *p){return release(OWNER(p,field));}
IDENTITY(IPropertyStore,store)
IDENTITY(INamedPropertyStore,named)
IDENTITY(IPropertyStoreCapabilities,caps)
IDENTITY(IObjectProvider,provider)

/* S_FALSE 表示本次略過。成功取得者才快取；工廠失敗後下次查詢可以重試。 */
static HRESULT open_source(Multiplex *m,Source *s){
    if(s->store || s->sets)return S_OK;
    if(s->opening)return E_PENDING;
    s->opening=TRUE;
    IPropertyStore *store=NULL;
    HRESULT hr=IDelayedPropertyStoreFactory_GetDelayedPropertyStore(m->factory,m->flags,s->id,&store_id,(void**)&store);
    s->opening=FALSE;
    if(SUCCEEDED(hr) && !store)hr=E_UNEXPECTED;
    if(FAILED(hr)){
        if(store)IPropertyStore_Release(store);
        return hr==E_NOTIMPL || hr==E_ACCESSDENIED || (m->flags&GPS_BESTEFFORT)?S_FALSE:hr;
    }
    s->store=store;
    return S_OK;
}
static IUnknown *source_object(Source *s){return s->store?(IUnknown*)s->store:(IUnknown*)s->sets;}

static HRESULT read_set(IPropertySetStorage *sets,REFPROPERTYKEY key,PROPVARIANT *out){
    IPropertyStorage *set=NULL;
    HRESULT hr=IPropertySetStorage_Open(sets,&key->fmtid,STGM_READ|STGM_SHARE_EXCLUSIVE,&set);
    if(hr==STG_E_FILENOTFOUND)return S_OK;
    if(FAILED(hr))return hr;
    PROPSPEC prop={.ulKind=PRSPEC_PROPID,.propid=key->pid};
    hr=IPropertyStorage_ReadMultiple(set,1,&prop,out);
    IPropertyStorage_Release(set);
    return hr;
}
static HRESULT get_value(Multiplex *m,REFPROPERTYKEY key,LPCWSTR name,PROPVARIANT *out){
    if(!out)return E_POINTER;
    *out=(PROPVARIANT){0};
    if(!key && !name)return E_POINTER;
    for(DWORD i=0;i<m->count;++i){
        Source *s=&m->sources[i];
        HRESULT hr=open_source(m,s);
        if(hr==S_FALSE)continue;
        if(FAILED(hr))return hr;
        if(name){
            INamedPropertyStore *named=NULL;
            hr=IUnknown_QueryInterface(source_object(s),&named_id,(void**)&named);
            if(hr==E_NOINTERFACE)continue;
            if(SUCCEEDED(hr)){
                hr=INamedPropertyStore_GetNamedValue(named,name,out);
                INamedPropertyStore_Release(named);
            }
        }else hr=s->store?IPropertyStore_GetValue(s->store,key,out):read_set(s->sets,key,out);
        if(FAILED(hr)){PropVariantClear(out);return hr;}
        if(out->vt!=VT_EMPTY)return hr;
    }
    return S_OK;
}
static HRESULT WINAPI store_get(IPropertyStore *p,REFPROPERTYKEY key,PROPVARIANT *out){
    return get_value(OWNER(p,store),key,NULL,out);
}
static HRESULT WINAPI named_get(INamedPropertyStore *p,LPCWSTR name,PROPVARIANT *out){
    return get_value(OWNER(p,named),NULL,name,out);
}
static HRESULT WINAPI store_set(IPropertyStore *p,REFPROPERTYKEY key,REFPROPVARIANT value){
    (void)p;(void)key;(void)value;return STG_E_ACCESSDENIED;
}
static HRESULT WINAPI store_commit(IPropertyStore *p){(void)p;return STG_E_ACCESSDENIED;}
static HRESULT WINAPI named_set(INamedPropertyStore *p,LPCWSTR name,REFPROPVARIANT value){
    (void)p;(void)name;(void)value;return STG_E_ACCESSDENIED;
}
static HRESULT WINAPI writable(IPropertyStoreCapabilities *p,REFPROPERTYKEY key){
    if(!key)return E_POINTER;
    Multiplex *m=OWNER(p,caps);
    for(DWORD i=0;i<m->count;++i){
        Source *s=&m->sources[i];
        HRESULT hr=open_source(m,s);
        if(hr==S_FALSE)continue;
        if(FAILED(hr))return hr;
        IPropertyStoreCapabilities *caps=NULL;
        hr=IUnknown_QueryInterface(source_object(s),&caps_id,(void**)&caps);
        if(hr==E_NOINTERFACE)continue;
        if(FAILED(hr))return hr;
        hr=IPropertyStoreCapabilities_IsPropertyWritable(caps,key);
        IPropertyStoreCapabilities_Release(caps);
        return hr;
    }
    return S_OK;
}
static HRESULT WINAPI query_object(IObjectProvider *p,REFGUID object,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!object || !iid)return E_POINTER;
    Multiplex *m=OWNER(p,provider);
    for(DWORD i=0;i<m->count;++i){
        Source *s=&m->sources[i];
        HRESULT hr=open_source(m,s);
        if(hr==S_FALSE)continue;
        if(FAILED(hr))return hr;
        IObjectProvider *provider=NULL;
        hr=IUnknown_QueryInterface(source_object(s),&provider_id,(void**)&provider);
        if(hr==E_NOINTERFACE)continue;
        if(FAILED(hr))return hr;
        hr=IObjectProvider_QueryObject(provider,object,iid,out);
        IObjectProvider_Release(provider);
        if(hr!=E_NOINTERFACE && hr!=HRESULT_FROM_WIN32(ERROR_NOT_FOUND))return hr;
    }
    return E_NOINTERFACE;
}

/* 每次列舉反映來源當前內容，保留鍵第一次出現的次序。GetAt 找到即停止開啟後續來源。 */
typedef union { PROPERTYKEY key; BSTR name; } Entry;
typedef struct { Entry *entries; DWORD count,capacity,index; BOOL names; } KeyList;
static HRESULT collect(KeyList *list,const PROPERTYKEY *key,BSTR name){
    for(DWORD i=0;i<list->count;++i){
        Entry *item=&list->entries[i];
        if(list->names?!lstrcmpW(item->name,name):item->key.pid==key->pid && same_guid(&item->key.fmtid,&key->fmtid)){
            if(name)SysFreeString(name);
            return S_OK;
        }
    }
    if(list->count==list->capacity){
        DWORD capacity=list->capacity?list->capacity*2:16;
        SIZE_T bytes;
        if(capacity<=list->capacity || __builtin_mul_overflow((SIZE_T)capacity,sizeof(Entry),&bytes)){SysFreeString(name);return E_OUTOFMEMORY;}
        Entry *entries=CoTaskMemRealloc(list->entries,bytes);
        if(!entries){SysFreeString(name);return E_OUTOFMEMORY;}
        list->capacity=capacity;list->entries=entries;
    }
    Entry *dest=&list->entries[list->count++];
    if(list->names)dest->name=name;else dest->key=*key;
    return S_OK;
}
static HRESULT collect_set(KeyList *list,IPropertySetStorage *sets,REFGUID fmtid){
    IPropertyStorage *set=NULL;
    HRESULT hr=IPropertySetStorage_Open(sets,fmtid,STGM_READ|STGM_SHARE_EXCLUSIVE,&set);
    if(FAILED(hr))return hr;
    IEnumSTATPROPSTG *props=NULL;
    hr=IPropertyStorage_Enum(set,&props);
    if(SUCCEEDED(hr)){
        while(list->count<=list->index){
            STATPROPSTG info;
            ULONG fetched=0;
            hr=IEnumSTATPROPSTG_Next(props,1,&info,&fetched);
            if(FAILED(hr) || !fetched)break;
            PROPERTYKEY key={*fmtid,info.propid};
            CoTaskMemFree(info.lpwstrName);
            hr=collect(list,&key,NULL);
            if(FAILED(hr))break;
        }
        IEnumSTATPROPSTG_Release(props);
    }
    IPropertyStorage_Release(set);
    return hr;
}
static HRESULT collect_sets(KeyList *list,IPropertySetStorage *sets){
    IEnumSTATPROPSETSTG *enumerator=NULL;
    HRESULT hr=IPropertySetStorage_Enum(sets,&enumerator);
    if(FAILED(hr))return hr;
    while(list->count<=list->index){
        STATPROPSETSTG info;ULONG fetched=0;
        hr=IEnumSTATPROPSETSTG_Next(enumerator,1,&info,&fetched);
        if(FAILED(hr) || !fetched)break;
        hr=collect_set(list,sets,&info.fmtid);
        if(FAILED(hr))break;
        /* 兩個分節共用 DocumentSummaryInformation 串流，Enum 僅列第一個。 */
        if(list->count<=list->index && same_guid(&info.fmtid,&doc_summary)){
            hr=collect_set(list,sets,&user_properties);
            if(hr==STG_E_FILENOTFOUND)hr=S_OK;
            if(FAILED(hr))break;
        }
    }
    IEnumSTATPROPSETSTG_Release(enumerator);
    return hr;
}
static HRESULT collect_source(KeyList *list,Source *s){
    if(!list->names && !s->store)return collect_sets(list,s->sets);
    INamedPropertyStore *named=NULL;
    DWORD count=0;
    HRESULT hr;
    if(list->names){
        hr=IUnknown_QueryInterface(source_object(s),&named_id,(void**)&named);
        if(hr==E_NOINTERFACE)return S_OK;
        if(FAILED(hr))return hr;
        hr=INamedPropertyStore_GetNameCount(named,&count);
    }else hr=IPropertyStore_GetCount(s->store,&count);
    for(DWORD i=0;SUCCEEDED(hr) && i<count && list->count<=list->index;++i){
        if(named){
            BSTR name=NULL;
            hr=INamedPropertyStore_GetNameAt(named,i,&name);
            if(SUCCEEDED(hr))hr=name?collect(list,NULL,name):E_UNEXPECTED;
        }else{
            PROPERTYKEY key;
            hr=IPropertyStore_GetAt(s->store,i,&key);
            if(SUCCEEDED(hr))hr=collect(list,&key,NULL);
        }
    }
    if(named)INamedPropertyStore_Release(named);
    return hr;
}
static HRESULT enumerate(Multiplex *m,BOOL names,DWORD index,DWORD *count,PROPERTYKEY *key,BSTR *name){
    if(count)*count=0;
    if(name)*name=NULL;
    if(key)*key=(PROPERTYKEY){0};
    KeyList list={.index=index,.names=names};
    HRESULT hr=S_OK;
    for(DWORD i=0;i<m->count && list.count<=index;++i){
        Source *source=&m->sources[i];
        hr=open_source(m,source);
        if(hr==S_FALSE)continue;
        if(SUCCEEDED(hr))hr=collect_source(&list,source);
        if(FAILED(hr))break;
    }
    if(SUCCEEDED(hr)){
        hr=S_OK;
        if(count)*count=list.count;
        else if(index>=list.count)hr=E_INVALIDARG;
        else if(key)*key=list.entries[index].key;
        else{*name=list.entries[index].name;list.entries[index].name=NULL;}
    }
    if(names)for(DWORD i=0;i<list.count;++i)SysFreeString(list.entries[i].name);
    CoTaskMemFree(list.entries);
    return hr;
}
static HRESULT WINAPI store_count(IPropertyStore *p,DWORD *out){return out?enumerate(OWNER(p,store),FALSE,MAXDWORD,out,NULL,NULL):E_POINTER;}
static HRESULT WINAPI store_at(IPropertyStore *p,DWORD i,PROPERTYKEY *out){return out?enumerate(OWNER(p,store),FALSE,i,NULL,out,NULL):E_POINTER;}
static HRESULT WINAPI named_count(INamedPropertyStore *p,DWORD *out){return out?enumerate(OWNER(p,named),TRUE,MAXDWORD,out,NULL,NULL):E_POINTER;}
static HRESULT WINAPI named_at(INamedPropertyStore *p,DWORD i,BSTR *out){return out?enumerate(OWNER(p,named),TRUE,i,NULL,NULL,out):E_POINTER;}

static const IPropertyStoreVtbl store_methods={store_query,store_add,store_release,store_count,store_at,store_get,store_set,store_commit};
static const INamedPropertyStoreVtbl named_methods={named_query,named_add,named_release,named_get,named_set,named_count,named_at};
static const IObjectProviderVtbl provider_methods={provider_query,provider_add,provider_release,query_object};
static const IPropertyStoreCapabilitiesVtbl caps_methods={caps_query,caps_add,caps_release,writable};

static HRESULT create_store(IUnknown **sources,IDelayedPropertyStoreFactory *factory,GETPROPERTYSTOREFLAGS flags,
                            const DWORD *ids,DWORD count,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid || (count && !sources && (!factory || !ids)))return E_INVALIDARG;
    SIZE_T bytes;
    if(__builtin_mul_overflow((SIZE_T)count,sizeof(Source),&bytes) || __builtin_add_overflow(bytes,sizeof(Multiplex),&bytes))return E_OUTOFMEMORY;
    Multiplex *m=CoTaskMemAlloc(bytes);
    if(!m)return E_OUTOFMEMORY;
    m->store.lpVtbl=&store_methods;m->named.lpVtbl=&named_methods;
    m->provider.lpVtbl=&provider_methods;m->caps.lpVtbl=&caps_methods;
    m->refs=1;m->count=0;m->flags=flags;m->factory=factory;
    if(factory)IDelayedPropertyStoreFactory_AddRef(factory);
    HRESULT hr=S_OK;
    for(DWORD i=0;i<count && SUCCEEDED(hr);++i){
        Source *s=&m->sources[m->count++];
        *s=(Source){0};
        if(factory)s->id=ids[i];
        else if(!sources[i])hr=E_INVALIDARG;
        else{
            hr=IUnknown_QueryInterface(sources[i],&store_id,(void**)&s->store);
            if(hr==E_NOINTERFACE)hr=IUnknown_QueryInterface(sources[i],&storage_id,(void**)&s->sets);
            if(SUCCEEDED(hr) && !s->store && !s->sets)hr=E_UNEXPECTED;
        }
    }
    if(SUCCEEDED(hr))hr=query(m,iid,out);
    release(m);
    return hr;
}
__declspec(dllexport) HRESULT WINAPI GuestCreateMultiplexPropertyStore(IUnknown **sources,DWORD count,REFIID iid,void **out){
    return create_store(sources,NULL,GPS_DEFAULT,NULL,count,iid,out);
}
__declspec(dllexport) HRESULT WINAPI GuestCreateDelayedMultiplexPropertyStore(GETPROPERTYSTOREFLAGS flags,
    IDelayedPropertyStoreFactory *factory,const DWORD *ids,DWORD count,REFIID iid,void **out){
    if(!factory){if(out)*out=NULL;return E_INVALIDARG;}
    return create_store(NULL,factory,flags,ids,count,iid,out);
}

_Static_assert(__builtin_types_compatible_p(__typeof__(GuestCreateMultiplexPropertyStore),__typeof__(PSCreateMultiplexPropertyStore)),"multiplex ABI");
_Static_assert(__builtin_types_compatible_p(__typeof__(GuestCreateDelayedMultiplexPropertyStore),__typeof__(PSCreateDelayedMultiplexPropertyStore)),"delayed multiplex ABI");
