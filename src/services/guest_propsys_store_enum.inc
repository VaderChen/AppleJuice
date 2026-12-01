/* 快照保存實際型別及名稱。Clone 共用快照，但各自維護游標；Next 的字串交由呼叫者釋放。 */
typedef struct {
    LONG refs;
    ULONG count;
    BOOL sets;
    union { STATPROPSTG *props; STATPROPSETSTG *formats; } items;
} AdapterStats;
typedef struct {
    union { IEnumSTATPROPSTG props; IEnumSTATPROPSETSTG sets; } iface;
    LONG refs;
    AdapterStats *stats;
    ULONG position;
} AdapterEnum;
static const IID prop_enum_iid={0x139,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID sets_enum_iid={0x13b,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static LPWSTR adapter_copy_name(LPCWSTR name)
{
    size_t count=(size_t)lstrlenW(name)+1,bytes;
    if(__builtin_mul_overflow(count,sizeof(WCHAR),&bytes))return NULL;
    LPWSTR copy=CoTaskMemAlloc(bytes);
    if(copy)for(size_t i=0;i<count;++i)copy[i]=name[i];
    return copy;
}
static AdapterStats *alloc_stats(ULONG count,BOOL sets)
{
    size_t bytes;
    if(__builtin_mul_overflow((size_t)count,sets?sizeof(STATPROPSETSTG):sizeof(STATPROPSTG),&bytes))
        return NULL;
    AdapterStats *stats=CoTaskMemAlloc(sizeof *stats);
    if(!stats)return NULL;
    *stats=(AdapterStats){.refs=1,.sets=sets};
    if(bytes && !(stats->items.props=CoTaskMemAlloc(bytes))){CoTaskMemFree(stats);return NULL;}
    return stats;
}
static void release_stats(AdapterStats *stats)
{
    if(!InterlockedDecrement(&stats->refs)){
        if(!stats->sets)for(ULONG i=0;i<stats->count;++i)CoTaskMemFree(stats->items.props[i].lpwstrName);
        CoTaskMemFree(stats->items.props);CoTaskMemFree(stats);
    }
}
static HRESULT enum_query(AdapterEnum *e,REFIID id,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!id)return E_POINTER;
    if(!same_guid(id,&id_unknown) && !same_guid(id,e->stats->sets?&sets_enum_iid:&prop_enum_iid))
        return E_NOINTERFACE;
    *out=e;InterlockedIncrement(&e->refs);return S_OK;
}
static HRESULT enum_next(AdapterEnum *e,ULONG wanted,void *out,ULONG *fetched)
{
    if(fetched)*fetched=0;
    if((!out && wanted) || (!fetched && wanted>1))return E_POINTER;
    ULONG n=e->stats->count-e->position;
    if(n>wanted)n=wanted;
    if(e->stats->sets){
        STATPROPSETSTG *items=out;
        for(ULONG i=0;i<n;++i)items[i]=e->stats->items.formats[e->position+i];
    }else{
        STATPROPSTG *items=out;
        for(ULONG i=0;i<n;++i){
            items[i]=e->stats->items.props[e->position+i];
            if(items[i].lpwstrName && !(items[i].lpwstrName=adapter_copy_name(items[i].lpwstrName))){
                while(i){--i;CoTaskMemFree(items[i].lpwstrName);items[i].lpwstrName=NULL;}
                return E_OUTOFMEMORY;
            }
        }
    }
    e->position+=n;if(fetched)*fetched=n;return n==wanted?S_OK:S_FALSE;
}
static HRESULT enum_skip(AdapterEnum *e,ULONG wanted)
{
    ULONG available=e->stats->count-e->position;
    if(wanted>available){e->position=e->stats->count;return S_FALSE;}
    e->position+=wanted;return S_OK;
}
static HRESULT new_adapter_enum(AdapterStats *stats,ULONG position,void **out);
#define ADAPTER_ENUM_METHODS(prefix,Type,Item) \
    static HRESULT WINAPI prefix##_query(Type *p,REFIID id,void **out){return enum_query((AdapterEnum *)p,id,out);} \
    static ULONG WINAPI prefix##_add(Type *p){return InterlockedIncrement(&((AdapterEnum *)p)->refs);} \
    static ULONG WINAPI prefix##_drop(Type *p){AdapterEnum *e=(AdapterEnum *)p;ULONG refs=InterlockedDecrement(&e->refs);if(!refs){release_stats(e->stats);CoTaskMemFree(e);}return refs;} \
    static HRESULT WINAPI prefix##_next(Type *p,ULONG n,Item *out,ULONG *got){return enum_next((AdapterEnum *)p,n,out,got);} \
    static HRESULT WINAPI prefix##_skip(Type *p,ULONG n){return enum_skip((AdapterEnum *)p,n);} \
    static HRESULT WINAPI prefix##_reset(Type *p){((AdapterEnum *)p)->position=0;return S_OK;} \
    static HRESULT WINAPI prefix##_clone(Type *p,Type **out){AdapterEnum *e=(AdapterEnum *)p;return new_adapter_enum(e->stats,e->position,(void **)out);} \
    static const Type##Vtbl prefix##_methods={prefix##_query,prefix##_add,prefix##_drop,prefix##_next,prefix##_skip,prefix##_reset,prefix##_clone};
ADAPTER_ENUM_METHODS(prop_enum,IEnumSTATPROPSTG,STATPROPSTG)
ADAPTER_ENUM_METHODS(sets_enum,IEnumSTATPROPSETSTG,STATPROPSETSTG)
#undef ADAPTER_ENUM_METHODS
static HRESULT new_adapter_enum(AdapterStats *stats,ULONG position,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;AdapterEnum *e=CoTaskMemAlloc(sizeof *e);
    if(!e)return E_OUTOFMEMORY;
    e->refs=1;e->stats=stats;e->position=position;
    if(stats->sets)e->iface.sets.lpVtbl=&sets_enum_methods;else e->iface.props.lpVtbl=&prop_enum_methods;
    InterlockedIncrement(&stats->refs);*out=e;return S_OK;
}
