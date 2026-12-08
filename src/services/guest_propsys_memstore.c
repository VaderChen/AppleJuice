/* 記憶體屬性儲存區的所有介面共用同一個不可變值集合。讀取或寫入客體物件時不持有鎖。 */
#define COBJMACROS
#define CONST_VTABLE
#include "guest_propsys_packet.h"
#include <propvarutil.h>
#include <ocidl.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    LONG refs;
    PROPERTYKEY key;
    BSTR name;
    PROPVARIANT value;
} MemoryEntry;
typedef struct { MemoryEntry *entry; PSC_STATE state; } MemoryCell;
typedef struct { LONG refs; DWORD count,numbered; MemoryCell cells[]; } MemoryList;
typedef struct {
    IPropertyStoreCache cache;
    INamedPropertyStore named;
    IPersistSerializedPropStorage2 persist;
    IPersistStream stream;
    IPropertyBag bag;
    LONG refs;
    SRWLOCK lock;
    MemoryList *list;
    DWORD flags;
    BOOL dirty;
} MemoryStore;
#define OWNER(p,member) CONTAINING_RECORD(p,MemoryStore,member)
static const IID id_unknown={0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID id_store={0x886d8eeb,0x8cf2,0x4446,{0x8d,2,0xcd,0xba,0x1d,0xbd,0xcf,0x99}};
static const IID id_cache={0x3017056d,0x9a91,0x4e90,{0x93,0x7d,0x74,0x6c,0x72,0xab,0xbf,0x4f}};
static const IID id_named={0x71604b0f,0x97b0,0x4764,{0x85,0x77,0x2f,0x13,0xe9,0x8a,0x14,0x22}};
static const IID id_persist={0xe318ad57,0x0aa0,0x450f,{0xac,0xa5,0x6f,0xab,0x71,3,0xd9,0x17}};
static const IID id_persist2={0x77effa68,0x4f98,0x4366,{0xba,0x72,0x57,0x3b,0x3d,0x88,5,0x71}};
static const IID id_basepersist={0x10c,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID id_stream={0x109,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID id_bag={0x55272a00,0x42cb,0x11ce,{0x81,0x35,0,0xaa,0,0x4b,0xb8,0x51}};
static const CLSID store_class={0x9a02e012,0x6303,0x4e1e,{0xb9,0xa1,0x63,0x0f,0x80,0x25,0x92,0xc5}};
static BOOL same_guid(REFGUID a,REFGUID b){return prop_bytes_equal((const BYTE *)a,(const BYTE *)b,16);}
static HRESULT copy_value(const PROPVARIANT *value,PROPVARIANT *out)
{
    *out=(PROPVARIANT){0};
    if((value->vt&0xf000U)==VT_ARRAY){
        HRESULT hr=value->parray?SafeArrayCopy(value->parray,&out->parray):S_OK;
        if(SUCCEEDED(hr))out->vt=value->vt;
        return hr;
    }
    return PropVariantCopy(out,value);
}
static void release_entry(MemoryEntry *entry)
{
    if(entry && !InterlockedDecrement(&entry->refs)){
        SysFreeString(entry->name);PropVariantClear(&entry->value);CoTaskMemFree(entry);
    }
}
static HRESULT new_entry(REFPROPERTYKEY key,LPCWSTR name,const PROPVARIANT *value,MemoryEntry **out)
{
    MemoryEntry *entry=CoTaskMemAlloc(sizeof *entry);
    if(!entry)return E_OUTOFMEMORY;
    *entry=(MemoryEntry){.refs=1};
    if(key)entry->key=*key;
    if(name && !(entry->name=SysAllocStringLen(name,lstrlenW(name)))){
        CoTaskMemFree(entry);return E_OUTOFMEMORY;
    }
    HRESULT hr=copy_value(value,&entry->value);
    if(FAILED(hr)){release_entry(entry);return hr;}
    *out=entry;return S_OK;
}
static MemoryList *new_list(DWORD count)
{
    size_t cells=0,bytes=0;
    if(__builtin_mul_overflow((size_t)count,sizeof(MemoryCell),&cells) ||
       __builtin_add_overflow(sizeof(MemoryList),cells,&bytes))return NULL;
    MemoryList *list=CoTaskMemAlloc(bytes);
    if(list){list->refs=1;list->count=0;list->numbered=0;}
    return list;
}
static void release_list(MemoryList *list)
{
    if(list && !InterlockedDecrement(&list->refs)){
        for(DWORD i=0;i<list->count;++i)release_entry(list->cells[i].entry);
        CoTaskMemFree(list);
    }
}
static MemoryList *snapshot(MemoryStore *store)
{
    AcquireSRWLockShared(&store->lock);
    MemoryList *list=store->list;
    if(list)InterlockedIncrement(&list->refs);
    ReleaseSRWLockShared(&store->lock);
    return list;
}
static int property_order(REFPROPERTYKEY left,REFPROPERTYKEY right)
{
    const BYTE *a=(const BYTE *)&left->fmtid,*b=(const BYTE *)&right->fmtid;
    for(unsigned i=0;i<16;++i)if(a[i]!=b[i])return (int)a[i]-(int)b[i];
    return left->pid==right->pid?0:left->pid<right->pid?-1:1;
}
static int compare_key(REFPROPERTYKEY key,LPCWSTR name,const MemoryEntry *entry)
{
    if(name || entry->name){
        if(!name || !entry->name)return name?1:-1;
        LPCWSTR other=entry->name;
        while(*name && *name==*other){++name;++other;}
        return (int)*name-(int)*other;
    }
    return property_order(key,&entry->key);
}
static BOOL locate(const MemoryList *list,REFPROPERTYKEY key,LPCWSTR name,DWORD *position)
{
    DWORD low=0,high=list?list->count:0;
    while(low<high){
        const DWORD mid=low+(high-low)/2;
        if(compare_key(key,name,list->cells[mid].entry)>0)low=mid+1;
        else high=mid;
    }
    *position=low;
    return list && low<list->count && !compare_key(key,name,list->cells[low].entry);
}
static void append_cell(MemoryList *list,MemoryEntry *entry,PSC_STATE state)
{
    InterlockedIncrement(&entry->refs);
    list->cells[list->count++]=(MemoryCell){entry,state};
    if(!entry->name)++list->numbered;
}
static HRESULT changed_list(const MemoryList *old,DWORD pos,BOOL present,MemoryEntry *replacement,
                            PSC_STATE state,MemoryList **out)
{
    const DWORD count=old?old->count:0;
    if(!present && count==MAXDWORD)return E_OUTOFMEMORY;
    MemoryList *next=new_list(count+!present);
    if(!next)return E_OUTOFMEMORY;
    for(DWORD i=0;i<pos;++i)append_cell(next,old->cells[i].entry,old->cells[i].state);
    append_cell(next,replacement,state);
    for(DWORD i=pos+present;i<count;++i)append_cell(next,old->cells[i].entry,old->cells[i].state);
    *out=next;return S_OK;
}
static HRESULT set_entry(MemoryStore *store,REFPROPERTYKEY key,LPCWSTR name,
                         const PROPVARIANT *value,PSC_STATE state,BOOL specify_state)
{
    if((!key && !name) || (unsigned)state>PSC_READONLY)return E_INVALIDARG;
    MemoryEntry *entry=NULL;
    HRESULT hr=S_OK;
    if(value){hr=new_entry(key,name,value,&entry);if(FAILED(hr))return hr;}
    for(;;){
        MemoryList *old=snapshot(store),*next=NULL;
        DWORD pos;BOOL present=locate(old,key,name,&pos);
        if(!present && !entry){release_list(old);hr=TYPE_E_ELEMENTNOTFOUND;break;}
        PSC_STATE next_state=specify_state?state:present?old->cells[pos].state:PSC_NORMAL;
        hr=changed_list(old,pos,present,entry?entry:old->cells[pos].entry,next_state,&next);
        if(FAILED(hr)){release_list(old);break;}
        AcquireSRWLockExclusive(&store->lock);
        const BOOL current=store->list==old;
        if(store->flags&FPSPS_READONLY)hr=STG_E_ACCESSDENIED;
        else if(current){
            store->list=next;
            if(!present && (store->flags&FPSPS_TREAT_NEW_VALUES_AS_DIRTY))store->dirty=TRUE;
            if(present && value)store->dirty=TRUE;
        }
        ReleaseSRWLockExclusive(&store->lock);
        if(current && SUCCEEDED(hr))release_list(old);else release_list(next);
        release_list(old);
        if(current || FAILED(hr))break;
    }
    release_entry(entry);return hr;
}
static HRESULT get_entry(MemoryStore *store,REFPROPERTYKEY key,LPCWSTR name,PROPVARIANT *value,PSC_STATE *state)
{
    if(value)*value=(PROPVARIANT){0};
    if(state)*state=PSC_NOTINSOURCE;
    if(!key && !name)return E_POINTER;
    MemoryList *list=snapshot(store);
    DWORD pos;HRESULT hr=S_OK;
    if(locate(list,key,name,&pos)){
        const MemoryCell *cell=&list->cells[pos];
        if(value)hr=copy_value(&cell->entry->value,value);
        if(state && SUCCEEDED(hr))*state=cell->state;
    }
    release_list(list);return hr;
}
static HRESULT query_memory(MemoryStore *store,REFIID iid,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_POINTER;
    if(same_guid(iid,&id_unknown) || same_guid(iid,&id_store) || same_guid(iid,&id_cache))*out=&store->cache;
    else if(same_guid(iid,&id_named))*out=&store->named;
    else if(same_guid(iid,&id_persist) || same_guid(iid,&id_persist2))*out=&store->persist;
    else if(same_guid(iid,&id_stream) || same_guid(iid,&id_basepersist))*out=&store->stream;
    else if(same_guid(iid,&id_bag))*out=&store->bag;
    else return E_NOINTERFACE;
    InterlockedIncrement(&store->refs);return S_OK;
}
static ULONG release_memory(MemoryStore *store)
{
    const ULONG refs=InterlockedDecrement(&store->refs);
    if(!refs){release_list(store->list);CoTaskMemFree(store);}
    return refs;
}
#define MEMORY_IDENTITY(Interface,field) \
    static HRESULT WINAPI field##_query(Interface *p,REFIID id,void **out){return query_memory(OWNER(p,field),id,out);} \
    static ULONG WINAPI field##_add(Interface *p){return InterlockedIncrement(&OWNER(p,field)->refs);} \
    static ULONG WINAPI field##_release(Interface *p){return release_memory(OWNER(p,field));}
MEMORY_IDENTITY(IPropertyStoreCache,cache)
MEMORY_IDENTITY(INamedPropertyStore,named)
MEMORY_IDENTITY(IPersistSerializedPropStorage2,persist)
MEMORY_IDENTITY(IPersistStream,stream)
MEMORY_IDENTITY(IPropertyBag,bag)

static HRESULT WINAPI cache_count(IPropertyStoreCache *p,DWORD *out)
{
    if(!out)return E_POINTER;
    MemoryList *list=snapshot(OWNER(p,cache));*out=list?list->numbered:0;
    release_list(list);return S_OK;
}
static HRESULT WINAPI cache_at(IPropertyStoreCache *p,DWORD i,PROPERTYKEY *out)
{
    if(!out)return E_POINTER;
    MemoryList *list=snapshot(OWNER(p,cache));HRESULT hr=E_INVALIDARG;
    if(list && i<list->numbered){*out=list->cells[i].entry->key;hr=S_OK;}
    release_list(list);return hr;
}
static HRESULT WINAPI cache_get(IPropertyStoreCache *p,REFPROPERTYKEY key,PROPVARIANT *out)
{return out?get_entry(OWNER(p,cache),key,NULL,out,NULL):E_POINTER;}
static HRESULT WINAPI cache_set(IPropertyStoreCache *p,REFPROPERTYKEY key,REFPROPVARIANT value)
{return value?set_entry(OWNER(p,cache),key,NULL,value,PSC_NORMAL,FALSE):E_POINTER;}
static HRESULT WINAPI cache_commit(IPropertyStoreCache *p)
{
    /* 這個物件即是記憶體中的變更來源，Commit 不寫入呼叫者的磁碟或串流。 */
    (void)p;return S_OK;
}
static HRESULT WINAPI cache_get_state(IPropertyStoreCache *p,REFPROPERTYKEY key,PSC_STATE *state)
{return state?get_entry(OWNER(p,cache),key,NULL,NULL,state):E_POINTER;}
static HRESULT WINAPI cache_get_both(IPropertyStoreCache *p,REFPROPERTYKEY key,PROPVARIANT *out,PSC_STATE *state)
{return out && state?get_entry(OWNER(p,cache),key,NULL,out,state):E_POINTER;}
static HRESULT WINAPI cache_set_state(IPropertyStoreCache *p,REFPROPERTYKEY key,PSC_STATE state)
{return set_entry(OWNER(p,cache),key,NULL,NULL,state,TRUE);}
static HRESULT WINAPI cache_set_both(IPropertyStoreCache *p,REFPROPERTYKEY key,REFPROPVARIANT value,PSC_STATE state)
{return value?set_entry(OWNER(p,cache),key,NULL,value,state,TRUE):E_POINTER;}
static HRESULT WINAPI named_get(INamedPropertyStore *p,LPCWSTR name,PROPVARIANT *out)
{return out?get_entry(OWNER(p,named),NULL,name,out,NULL):E_POINTER;}
static HRESULT WINAPI named_set(INamedPropertyStore *p,LPCWSTR name,REFPROPVARIANT value)
{return value?set_entry(OWNER(p,named),NULL,name,value,PSC_NORMAL,FALSE):E_POINTER;}
static HRESULT WINAPI named_count(INamedPropertyStore *p,DWORD *out)
{
    if(!out)return E_POINTER;
    MemoryList *list=snapshot(OWNER(p,named));*out=list?list->count-list->numbered:0;
    release_list(list);return S_OK;
}
static HRESULT WINAPI named_at(INamedPropertyStore *p,DWORD i,BSTR *out)
{
    if(!out)return E_POINTER;
    *out=NULL;
    MemoryList *list=snapshot(OWNER(p,named));HRESULT hr=E_INVALIDARG;
    if(list && i<list->count-list->numbered){
        const BSTR name=list->cells[list->numbered+i].entry->name;
        *out=SysAllocStringLen(name,SysStringLen(name));hr=*out?S_OK:E_OUTOFMEMORY;
    }
    release_list(list);return hr;
}
#include "guest_propsys_memstore_persist.inc"
#include "guest_mf_propvariant_stream.inc"
#include "guest_propsys_set_storage.inc"
#include "guest_propsys_store_adapter.inc"
