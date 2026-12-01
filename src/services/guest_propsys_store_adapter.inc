/* IPropertyStore 的值由來源持有。每個 FMTID 只另外保存 OLE 的名稱、類別與時間。 */
#include <shobjidl.h>
#include "guest_propsys_store_enum.inc"
typedef struct AdapterFormat {
    struct AdapterFormat *next;
    LONG refs;
    BOOL created,revoked;
    ULONG revision;
    STATPROPSETSTG stat;
    MemoryStore names;
} AdapterFormat;
typedef struct {
    IPropertySetStorage sets;
    IPropertyStore store;
    IPropertyStoreCapabilities caps;
    IObjectProvider provider;
    LONG refs;
    IPropertyStore *source;
    AdapterFormat *formats;
    BOOL changing_formats;
} StoreAdapter;
typedef struct {
    IPropertyStorage iface;
    LONG refs;
    DWORD mode;
    StoreAdapter *adapter;
    AdapterFormat *format;
    MemoryStore values,names;
    STATPROPSETSTG stat;
    ULONG revision;
    BOOL metadata_dirty,committing;
} AdapterSet;
static const IID prop_storage_iid={0x138,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID provider_iid={0xa6087428,0x3be3,0x4d73,{0xb3,8,0x7c,4,0xa5,0x40,0xbf,0x1a}};
static AdapterFormat *lookup_format(StoreAdapter *a,REFGUID id)
{
    for(AdapterFormat *f=a->formats;f;f=f->next)if(same_guid(&f->stat.fmtid,id))return f;
    return NULL;
}
static void release_format(AdapterFormat *f)
{
    if(!InterlockedDecrement(&f->refs)){release_list(f->names.list);CoTaskMemFree(f);}
}
static ULONG release_adapter(StoreAdapter *a)
{
    ULONG refs=InterlockedDecrement(&a->refs);
    if(!refs){
        while(a->formats){AdapterFormat *f=a->formats;a->formats=f->next;release_format(f);}
        IPropertyStore_Release(a->source);CoTaskMemFree(a);
    }
    return refs;
}
static HRESULT query_adapter(StoreAdapter *a,REFIID id,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!id)return E_POINTER;
    if(same_guid(id,&id_unknown) || same_guid(id,&set_storage_iid))*out=&a->sets;
    else if(same_guid(id,&id_store))*out=&a->store;
    else if(same_guid(id,&capabilities_iid))*out=&a->caps;
    else if(same_guid(id,&provider_iid))*out=&a->provider;
    else return E_NOINTERFACE;
    InterlockedIncrement(&a->refs);return S_OK;
}
#define ADAPTER_OWNER(p,member) CONTAINING_RECORD(p,StoreAdapter,member)
#define ADAPTER_IDENTITY(Type,field) \
    static HRESULT WINAPI adapter_##field##_query(Type *p,REFIID id,void **out){return query_adapter(ADAPTER_OWNER(p,field),id,out);} \
    static ULONG WINAPI adapter_##field##_add(Type *p){return InterlockedIncrement(&ADAPTER_OWNER(p,field)->refs);} \
    static ULONG WINAPI adapter_##field##_release(Type *p){return release_adapter(ADAPTER_OWNER(p,field));}
ADAPTER_IDENTITY(IPropertySetStorage,sets)
ADAPTER_IDENTITY(IPropertyStore,store)
ADAPTER_IDENTITY(IPropertyStoreCapabilities,caps)
ADAPTER_IDENTITY(IObjectProvider,provider)
#undef ADAPTER_IDENTITY
static HRESULT WINAPI adapter_count(IPropertyStore *p,DWORD *out){return IPropertyStore_GetCount(ADAPTER_OWNER(p,store)->source,out);}
static HRESULT WINAPI adapter_at(IPropertyStore *p,DWORD i,PROPERTYKEY *out){return IPropertyStore_GetAt(ADAPTER_OWNER(p,store)->source,i,out);}
static HRESULT WINAPI adapter_get(IPropertyStore *p,REFPROPERTYKEY key,PROPVARIANT *out){return IPropertyStore_GetValue(ADAPTER_OWNER(p,store)->source,key,out);}
static HRESULT WINAPI adapter_set(IPropertyStore *p,REFPROPERTYKEY key,REFPROPVARIANT v){return IPropertyStore_SetValue(ADAPTER_OWNER(p,store)->source,key,v);}
static HRESULT WINAPI adapter_commit(IPropertyStore *p){return IPropertyStore_Commit(ADAPTER_OWNER(p,store)->source);}
static HRESULT WINAPI adapter_writable(IPropertyStoreCapabilities *p,REFPROPERTYKEY key)
{
    if(!key)return E_POINTER;
    IPropertyStoreCapabilities *caps=NULL;
    HRESULT hr=IPropertyStore_QueryInterface(ADAPTER_OWNER(p,caps)->source,&capabilities_iid,(void **)&caps);
    if(hr==E_NOINTERFACE)return S_OK;
    if(SUCCEEDED(hr)){hr=IPropertyStoreCapabilities_IsPropertyWritable(caps,key);IPropertyStoreCapabilities_Release(caps);}
    return hr;
}
static HRESULT WINAPI adapter_object(IObjectProvider *p,REFGUID object,REFIID id,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!object || !id)return E_POINTER;
    IPropertyStore *source=ADAPTER_OWNER(p,provider)->source;
    static const GUID zero={0};
    if(same_guid(object,&id_store) || same_guid(object,&zero))return IPropertyStore_QueryInterface(source,id,out);
    IObjectProvider *provider=NULL;
    HRESULT hr=IPropertyStore_QueryInterface(source,&provider_iid,(void **)&provider);
    if(SUCCEEDED(hr)){hr=IObjectProvider_QueryObject(provider,object,id,out);IObjectProvider_Release(provider);}
    return hr;
}
static HRESULT backing_keys(StoreAdapter *a,const GUID *format,PropertyKeys *keys)
{
    DWORD count=0;HRESULT hr=IPropertyStore_GetCount(a->source,&count);
    for(DWORD i=0;i<count && SUCCEEDED(hr);++i){
        PROPERTYKEY key;hr=IPropertyStore_GetAt(a->source,i,&key);
        if(FAILED(hr))break;
        if(format && !same_guid(&key.fmtid,format))continue;
        PROPVARIANT v={0};hr=IPropertyStore_GetValue(a->source,&key,&v);
        if(SUCCEEDED(hr) && v.vt!=VT_EMPTY)hr=change_key(keys,&key,TRUE);
        PropVariantClear(&v);
    }
    return hr;
}
static HRESULT set_keys(AdapterSet *s,PropertyKeys *keys)
{
    HRESULT hr=backing_keys(s->adapter,&s->format->stat.fmtid,keys);
    MemoryList *pending=snapshot(&s->values);
    for(DWORD i=0;pending && i<pending->count && SUCCEEDED(hr);++i){
        MemoryEntry *e=pending->cells[i].entry;hr=change_key(keys,&e->key,e->value.vt!=VT_EMPTY);
    }
    release_list(pending);return hr;
}
static HRESULT set_access(AdapterSet *s,BOOL write)
{
    if(s->format->revoked)return STG_E_REVERTED;
    if(write && s->committing)return STG_E_INUSE;
    if(write?(s->mode&3)==STGM_READ:(s->mode&3)==STGM_WRITE)return STG_E_ACCESSDENIED;
    return S_OK;
}
static void begin_metadata(AdapterSet *s)
{
    if(s->mode&STGM_TRANSACTED){
        if(!s->metadata_dirty){
            s->names.list=snapshot(&s->format->names);s->stat=s->format->stat;
            s->revision=s->format->revision;s->metadata_dirty=TRUE;
        }
    }else ++s->format->revision;
}
static MemoryStore *set_names(AdapterSet *s){return s->metadata_dirty?&s->names:&s->format->names;}
static STATPROPSETSTG *set_stat(AdapterSet *s){return s->metadata_dirty?&s->stat:&s->format->stat;}
static void revert_set(AdapterSet *s)
{
    MemoryList *values=s->values.list,*names=s->names.list;
    s->values.list=NULL;s->names.list=NULL;s->metadata_dirty=FALSE;
    release_list(values);release_list(names);
}
static HRESULT WINAPI handle_query(IPropertyStorage *p,REFIID id,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!id)return E_POINTER;
    if(!same_guid(id,&prop_storage_iid) && !same_guid(id,&id_unknown))return E_NOINTERFACE;
    *out=p;InterlockedIncrement(&((AdapterSet *)p)->refs);return S_OK;
}
static ULONG WINAPI handle_add(IPropertyStorage *p){return InterlockedIncrement(&((AdapterSet *)p)->refs);}
static ULONG WINAPI handle_drop(IPropertyStorage *p)
{
    AdapterSet *s=(AdapterSet *)p;ULONG refs=InterlockedDecrement(&s->refs);
    if(!refs){revert_set(s);release_format(s->format);release_adapter(s->adapter);LocalFree(s);}
    return refs;
}
static HRESULT handle_value(AdapterSet *s,REFPROPERTYKEY key,PROPVARIANT *out)
{
    PSC_STATE state;HRESULT hr=get_entry(&s->values,key,NULL,out,&state);
    if(SUCCEEDED(hr) && state!=PSC_DIRTY)hr=IPropertyStore_GetValue(s->adapter->source,key,out);
    return hr;
}
static BOOL same_property_name(AdapterSet *s,LPCWSTR a,LPCWSTR b)
{
    if(!(set_stat(s)->grfFlags&PROPSETFLAG_CASE_SENSITIVE))return !lstrcmpiW(a,b);
    while(*a && *a==*b){++a;++b;}return *a==*b;
}
static PROPID find_named_id(AdapterSet *s,LPCWSTR name)
{
    MemoryList *list=snapshot(set_names(s));PROPID id=PID_ILLEGAL;
    for(DWORD i=0;list && i<list->count;++i){
        MemoryEntry *e=list->cells[i].entry;
        if(e->value.vt==VT_LPWSTR && same_property_name(s,e->value.pwszVal,name)){id=e->key.pid;break;}
    }
    release_list(list);return id;
}
static HRESULT change_name(AdapterSet *s,PROPID id,LPCWSTR name)
{
    if(id==PID_ILLEGAL)return S_OK;
    PROPERTYKEY key={s->format->stat.fmtid,id};PROPVARIANT v={0};
    if(name){
        PROPID previous=find_named_id(s,name);
        if(previous!=PID_ILLEGAL && previous!=id){
            PROPERTYKEY old={key.fmtid,previous};
            HRESULT hr=set_entry(set_names(s),&old,NULL,&v,PSC_NORMAL,TRUE);
            if(FAILED(hr))return hr;
        }
        v.vt=VT_LPWSTR;v.pwszVal=(LPWSTR)name;
    }
    return set_entry(set_names(s),&key,NULL,&v,PSC_NORMAL,TRUE);
}
static HRESULT resolve_spec(AdapterSet *s,const PROPSPEC *spec,BOOL create,PROPID first,PROPERTYKEY *key)
{
    key->fmtid=s->format->stat.fmtid;
    if(spec->ulKind==PRSPEC_PROPID){key->pid=spec->propid;return key->pid==PID_ILLEGAL?S_FALSE:S_OK;}
    if(spec->ulKind!=PRSPEC_LPWSTR || !spec->lpwstr)return E_INVALIDARG;
    key->pid=find_named_id(s,spec->lpwstr);
    if(key->pid!=PID_ILLEGAL)return S_OK;
    if(!create)return S_FALSE;
    if(first<PID_FIRST_USABLE || first>=PID_MIN_READONLY)return STG_E_INVALIDPARAMETER;
    PropertyKeys keys={0};HRESULT hr=set_keys(s,&keys);
    MemoryList *names=snapshot(set_names(s));
    for(DWORD i=0;names && i<names->count && SUCCEEDED(hr);++i){
        MemoryEntry *e=names->cells[i].entry;
        if(e->value.vt==VT_LPWSTR)hr=change_key(&keys,&e->key,TRUE);
    }
    release_list(names);
    for(DWORD i=0;i<keys.count && keys.keys[i].pid<=first;++i)if(keys.keys[i].pid==first)++first;
    CoTaskMemFree(keys.keys);
    if(FAILED(hr))return hr;
    if(first>=PID_MIN_READONLY)return STG_E_MEDIUMFULL;
    key->pid=first;begin_metadata(s);return change_name(s,first,spec->lpwstr);
}
static HRESULT WINAPI handle_read(IPropertyStorage *p,ULONG n,const PROPSPEC *spec,PROPVARIANT *out)
{
    if(n && (!spec || !out))return E_POINTER;
    for(ULONG i=0;i<n;++i)out[i]=(PROPVARIANT){0};
    AdapterSet *s=(AdapterSet *)p;HRESULT hr=set_access(s,FALSE);BOOL found=FALSE;
    for(ULONG i=0;i<n && SUCCEEDED(hr);++i){
        PROPERTYKEY key;hr=resolve_spec(s,&spec[i],FALSE,0,&key);
        if(hr==S_OK)hr=handle_value(s,&key,&out[i]);
        if(SUCCEEDED(hr) && out[i].vt!=VT_EMPTY)found=TRUE;
    }
    if(FAILED(hr)){for(ULONG i=0;i<n;++i)PropVariantClear(&out[i]);return hr;}
    return found?S_OK:S_FALSE;
}
static HRESULT handle_change_values(AdapterSet *s,ULONG n,const PROPSPEC *spec,const PROPVARIANT *values,PROPID first)
{
    if(n && !spec)return E_POINTER;
    HRESULT hr=set_access(s,TRUE);
    for(ULONG i=0;i<n && SUCCEEDED(hr);++i){
        PROPERTYKEY key;hr=resolve_spec(s,&spec[i],values!=NULL,first,&key);
        if(hr!=S_OK)continue;
        if(key.pid>=PID_MIN_READONLY || key.pid==PID_DICTIONARY)return STG_E_INVALIDPARAMETER;
        PROPVARIANT empty={0};const PROPVARIANT *value=values?&values[i]:&empty;
        hr=s->mode&STGM_TRANSACTED?set_entry(&s->values,&key,NULL,value,PSC_DIRTY,TRUE):
            IPropertyStore_SetValue(s->adapter->source,&key,value);
    }
    return FAILED(hr)?hr:S_OK;
}
static HRESULT WINAPI handle_write(IPropertyStorage *p,ULONG n,const PROPSPEC *spec,const PROPVARIANT *v,PROPID first)
{return n && !v?E_POINTER:handle_change_values((AdapterSet *)p,n,spec,v,first);}
static HRESULT WINAPI handle_delete(IPropertyStorage *p,ULONG n,const PROPSPEC *spec)
{return handle_change_values((AdapterSet *)p,n,spec,NULL,0);}
static HRESULT WINAPI handle_read_names(IPropertyStorage *p,ULONG n,const PROPID *ids,LPOLESTR *out)
{
    if(n && (!ids || !out))return E_POINTER;
    for(ULONG i=0;i<n;++i)out[i]=NULL;
    AdapterSet *s=(AdapterSet *)p;BOOL found=FALSE;HRESULT hr=set_access(s,FALSE);
    for(ULONG i=0;i<n && SUCCEEDED(hr);++i){
        PROPERTYKEY key={s->format->stat.fmtid,ids[i]};PROPVARIANT v={0};
        hr=get_entry(set_names(s),&key,NULL,&v,NULL);
        if(SUCCEEDED(hr) && v.vt==VT_LPWSTR){out[i]=v.pwszVal;found=TRUE;}else PropVariantClear(&v);
    }
    if(FAILED(hr)){for(ULONG i=0;i<n;++i){CoTaskMemFree(out[i]);out[i]=NULL;}return hr;}
    return found?S_OK:S_FALSE;
}
static HRESULT handle_change_names(AdapterSet *s,ULONG n,const PROPID *ids,LPOLESTR const *names)
{
    if(n && !ids)return E_POINTER;
    HRESULT hr=set_access(s,TRUE);
    if(n && SUCCEEDED(hr))begin_metadata(s);
    for(ULONG i=0;i<n && SUCCEEDED(hr);++i){
        if(ids[i]==PID_ILLEGAL)continue;
        if(names && !names[i])return E_INVALIDARG;
        hr=change_name(s,ids[i],names?names[i]:NULL);
    }
    return hr;
}
static HRESULT WINAPI handle_write_names(IPropertyStorage *p,ULONG n,const PROPID *ids,LPOLESTR const *names)
{return n && !names?E_POINTER:handle_change_names((AdapterSet *)p,n,ids,names);}
static HRESULT WINAPI handle_delete_names(IPropertyStorage *p,ULONG n,const PROPID *ids)
{return handle_change_names((AdapterSet *)p,n,ids,NULL);}
static HRESULT WINAPI handle_commit(IPropertyStorage *p,DWORD flags)
{
    AdapterSet *s=(AdapterSet *)p;HRESULT hr=set_access(s,TRUE);
    if(FAILED(hr))return hr;
    if(s->metadata_dirty && s->format->revision!=s->revision && !(flags&STGC_OVERWRITE))return STG_E_NOTCURRENT;
    s->committing=TRUE;
    MemoryList *pending=snapshot(&s->values);
    for(DWORD i=0;pending && i<pending->count && SUCCEEDED(hr);++i){
        const MemoryEntry *e=pending->cells[i].entry;
        hr=IPropertyStore_SetValue(s->adapter->source,&e->key,&e->value);
    }
    if(SUCCEEDED(hr))hr=IPropertyStore_Commit(s->adapter->source);
    if(SUCCEEDED(hr) && s->format->revoked)hr=STG_E_REVERTED;
    if(SUCCEEDED(hr) && s->metadata_dirty){
        if(s->format->revision!=s->revision && !(flags&STGC_OVERWRITE))hr=STG_E_NOTCURRENT;
        else{
            MemoryList *old=s->format->names.list;
            s->format->names.list=s->names.list;s->names.list=NULL;s->format->stat=s->stat;
            ++s->format->revision;release_list(old);
        }
    }
    if(SUCCEEDED(hr))revert_set(s);
    release_list(pending);s->committing=FALSE;return hr;
}
static HRESULT WINAPI handle_revert(IPropertyStorage *p)
{
    AdapterSet *s=(AdapterSet *)p;
    if(s->format->revoked)return STG_E_REVERTED;
    if(s->committing)return STG_E_INUSE;
    if(s->mode&STGM_TRANSACTED)revert_set(s);
    return S_OK;
}
static HRESULT WINAPI handle_enum(IPropertyStorage *p,IEnumSTATPROPSTG **out)
{
    if(!out)return E_POINTER;
    *out=NULL;AdapterSet *s=(AdapterSet *)p;HRESULT hr=set_access(s,FALSE);
    PropertyKeys keys={0};AdapterStats *stats=NULL;
    if(SUCCEEDED(hr))hr=set_keys(s,&keys);
    if(SUCCEEDED(hr) && !(stats=alloc_stats(keys.count,FALSE)))hr=E_OUTOFMEMORY;
    for(DWORD i=0;i<keys.count && SUCCEEDED(hr);++i){
        const PROPERTYKEY *key=&keys.keys[i];
        if(key->pid<PID_FIRST_USABLE || key->pid>=PID_MIN_READONLY)continue;
        PROPVARIANT v={0};hr=handle_value(s,key,&v);
        if(SUCCEEDED(hr) && v.vt!=VT_EMPTY){
            STATPROPSTG *item=&stats->items.props[stats->count];
            *item=(STATPROPSTG){.propid=key->pid,.vt=v.vt};
            hr=handle_read_names(p,1,&key->pid,&item->lpwstrName);
            if(SUCCEEDED(hr))++stats->count;
        }
        PropVariantClear(&v);
    }
    if(SUCCEEDED(hr))hr=new_adapter_enum(stats,0,(void **)out);
    if(stats)release_stats(stats);
    CoTaskMemFree(keys.keys);return hr;
}
static HRESULT WINAPI handle_times(IPropertyStorage *p,const FILETIME *created,const FILETIME *accessed,const FILETIME *modified)
{
    AdapterSet *s=(AdapterSet *)p;HRESULT hr=set_access(s,TRUE);
    if(FAILED(hr))return hr;
    begin_metadata(s);STATPROPSETSTG *stat=set_stat(s);
    if(created)stat->ctime=*created;
    if(accessed)stat->atime=*accessed;
    if(modified)stat->mtime=*modified;
    return S_OK;
}
static HRESULT WINAPI handle_class(IPropertyStorage *p,REFCLSID cls)
{
    if(!cls)return E_POINTER;
    AdapterSet *s=(AdapterSet *)p;HRESULT hr=set_access(s,TRUE);
    if(SUCCEEDED(hr)){begin_metadata(s);set_stat(s)->clsid=*cls;}return hr;
}
static HRESULT WINAPI handle_stat(IPropertyStorage *p,STATPROPSETSTG *out)
{
    if(!out)return E_POINTER;
    AdapterSet *s=(AdapterSet *)p;
    if(s->format->revoked)return STG_E_REVERTED;
    *out=*set_stat(s);return S_OK;
}
static const IPropertyStorageVtbl handle_methods={handle_query,handle_add,handle_drop,handle_read,handle_write,
    handle_delete,handle_read_names,handle_write_names,handle_delete_names,handle_commit,handle_revert,
    handle_enum,handle_times,handle_class,handle_stat};
static void unlink_format(StoreAdapter *a,AdapterFormat *f)
{
    AdapterFormat **at=&a->formats;
    while(*at && *at!=f)at=&(*at)->next;
    if(*at){*at=f->next;f->revoked=TRUE;release_format(f);}
}
static HRESULT clear_format(StoreAdapter *a,const PropertyKeys *keys)
{
    /* 先保留整組舊值；來源在刪除途中拒絕寫入時，還原已經交給來源的項目。 */
    MemoryStore original={0};HRESULT hr=S_OK;
    for(DWORD i=0;i<keys->count && SUCCEEDED(hr);++i){
        PROPVARIANT v={0};hr=IPropertyStore_GetValue(a->source,&keys->keys[i],&v);
        if(SUCCEEDED(hr))hr=set_entry(&original,&keys->keys[i],NULL,&v,PSC_NORMAL,TRUE);
        PropVariantClear(&v);
    }
    const PROPVARIANT empty={0};DWORD written=0;
    while(written<keys->count && SUCCEEDED(hr)){
        hr=IPropertyStore_SetValue(a->source,&keys->keys[written],&empty);
        if(SUCCEEDED(hr))++written;
    }
    if(FAILED(hr))while(written){
        const MemoryEntry *e=original.list->cells[--written].entry;
        IPropertyStore_SetValue(a->source,&e->key,&e->value);
    }
    release_list(original.list);return hr;
}
static HRESULT access_format(StoreAdapter *a,REFFMTID id,const CLSID *cls,DWORD flags,DWORD mode,BOOL create,IPropertyStorage **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!id)return E_POINTER;
    if((mode&3)==3 || (!create && mode&STGM_CREATE))return STG_E_INVALIDFLAG;
    if(create && (mode&3)==STGM_READ)return STG_E_ACCESSDENIED;
    if(a->changing_formats)return STG_E_INUSE;
    a->changing_formats=TRUE;
    PropertyKeys keys={0};HRESULT hr=backing_keys(a,id,&keys);
    AdapterFormat *old=lookup_format(a,id),*fresh=NULL;
    const BOOL exists=(old && old->created) || keys.count;
    if(SUCCEEDED(hr)){
        if(create && exists && !(mode&STGM_CREATE))hr=STG_E_FILEALREADYEXISTS;
        if(!create && !exists)hr=STG_E_FILENOTFOUND;
    }
    if(SUCCEEDED(hr) && (create || !old)){
        fresh=CoTaskMemAlloc(sizeof *fresh);
        if(!fresh)hr=E_OUTOFMEMORY;
        else{
            *fresh=(AdapterFormat){.refs=1,.created=create,.stat={.fmtid=*id,.grfFlags=flags,.dwOSVersion=0xffffffff}};
            if(cls)fresh->stat.clsid=*cls;
        }
    }
    AdapterSet *s=NULL;
    if(SUCCEEDED(hr) && !(s=LocalAlloc(LPTR,sizeof *s)))hr=E_OUTOFMEMORY;
    if(SUCCEEDED(hr) && create && keys.count)hr=clear_format(a,&keys);
    if(SUCCEEDED(hr)){
        if(fresh){
            if(old)unlink_format(a,old);
            fresh->next=a->formats;a->formats=fresh;old=fresh;
        }
        s->iface.lpVtbl=&handle_methods;s->refs=1;s->mode=mode;s->adapter=a;s->format=old;
        InterlockedIncrement(&a->refs);InterlockedIncrement(&old->refs);*out=&s->iface;
    }else{if(fresh)release_format(fresh);LocalFree(s);}
    CoTaskMemFree(keys.keys);a->changing_formats=FALSE;return hr;
}
static HRESULT WINAPI adapter_create(IPropertySetStorage *p,REFFMTID id,const CLSID *cls,DWORD flags,DWORD mode,IPropertyStorage **out)
{return access_format(ADAPTER_OWNER(p,sets),id,cls,flags,mode,TRUE,out);}
static HRESULT WINAPI adapter_open(IPropertySetStorage *p,REFFMTID id,DWORD mode,IPropertyStorage **out)
{return access_format(ADAPTER_OWNER(p,sets),id,NULL,0,mode,FALSE,out);}
static HRESULT WINAPI adapter_delete(IPropertySetStorage *p,REFFMTID id)
{
    if(!id)return E_POINTER;
    StoreAdapter *a=ADAPTER_OWNER(p,sets);
    if(a->changing_formats)return STG_E_INUSE;
    a->changing_formats=TRUE;
    PropertyKeys keys={0};HRESULT hr=backing_keys(a,id,&keys);
    AdapterFormat *f=lookup_format(a,id);
    if(SUCCEEDED(hr) && !(f && f->created) && !keys.count)hr=STG_E_FILENOTFOUND;
    if(SUCCEEDED(hr))hr=clear_format(a,&keys);
    if(SUCCEEDED(hr) && f)unlink_format(a,f);
    CoTaskMemFree(keys.keys);a->changing_formats=FALSE;return hr;
}
static HRESULT WINAPI adapter_enum(IPropertySetStorage *p,IEnumSTATPROPSETSTG **out)
{
    if(!out)return E_POINTER;
    *out=NULL;StoreAdapter *a=ADAPTER_OWNER(p,sets);PropertyKeys keys={0},formats={0};
    HRESULT hr=backing_keys(a,NULL,&keys);
    for(DWORD i=0;i<keys.count && SUCCEEDED(hr);++i){
        PROPERTYKEY key={keys.keys[i].fmtid,0};hr=change_key(&formats,&key,TRUE);
    }
    for(AdapterFormat *f=a->formats;f && SUCCEEDED(hr);f=f->next)if(f->created){
        PROPERTYKEY key={f->stat.fmtid,0};hr=change_key(&formats,&key,TRUE);
    }
    AdapterStats *stats=NULL;
    if(SUCCEEDED(hr) && !(stats=alloc_stats(formats.count,TRUE)))hr=E_OUTOFMEMORY;
    if(SUCCEEDED(hr)){
        for(DWORD i=0;i<formats.count;++i){
            const GUID *id=&formats.keys[i].fmtid;AdapterFormat *f=lookup_format(a,id);
            stats->items.formats[stats->count++]=f?f->stat:(STATPROPSETSTG){.fmtid=*id,.dwOSVersion=0xffffffff};
        }
        hr=new_adapter_enum(stats,0,(void **)out);release_stats(stats);
    }
    CoTaskMemFree(keys.keys);CoTaskMemFree(formats.keys);return hr;
}
static const IPropertySetStorageVtbl adapter_sets_methods={adapter_sets_query,adapter_sets_add,adapter_sets_release,adapter_create,adapter_open,adapter_delete,adapter_enum};
static const IPropertyStoreVtbl adapter_store_methods={adapter_store_query,adapter_store_add,adapter_store_release,adapter_count,adapter_at,adapter_get,adapter_set,adapter_commit};
static const IPropertyStoreCapabilitiesVtbl adapter_caps_methods={adapter_caps_query,adapter_caps_add,adapter_caps_release,adapter_writable};
static const IObjectProviderVtbl adapter_provider_methods={adapter_provider_query,adapter_provider_add,adapter_provider_release,adapter_object};
__declspec(dllexport) HRESULT WINAPI GuestPSCreateAdapterFromPropertyStore(IPropertyStore *source,REFIID id,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!source || !id)return E_POINTER;
    StoreAdapter *a=CoTaskMemAlloc(sizeof *a);
    if(!a)return E_OUTOFMEMORY;
    *a=(StoreAdapter){.sets={&adapter_sets_methods},.store={&adapter_store_methods},.caps={&adapter_caps_methods},
        .provider={&adapter_provider_methods},.refs=1,.source=source};
    IPropertyStore_AddRef(source);
    HRESULT hr=query_adapter(a,id,out);release_adapter(a);return hr;
}
