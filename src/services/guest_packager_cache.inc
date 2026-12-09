// 每筆快取擁有可持久化的資料，可獨立於來源的控制代碼與資料物件存活。
static HRESULT cache_format(const FORMATETC *format,BOOL implicit) {
    if(!format)return E_POINTER;
    if(format->ptd)return DV_E_DVTARGETDEVICE;
    if(format->lindex!=-1)return DV_E_LINDEX;
    if(!image_aspect(format->dwAspect))return DV_E_DVASPECT;
    if(implicit && !format->cfFormat && !format->tymed)return S_OK;
    const DWORD medium=presentation_medium(format->cfFormat);
    if(!medium)return DV_E_CLIPFORMAT;
    return (format->tymed&medium)?S_OK:DV_E_TYMED;
}

static void notify_cache_change(Package *package,DWORD aspect) {
    if(package->data_advises)IDataAdviseHolder_SendOnDataChange(package->data_advises,&package->data,0,0);
    if(package->view_aspect==aspect)notify_view(package);
}

static HRESULT refresh_cache_link(Package *package,unsigned index);

static HRESULT cache_store(Package *package,FORMATETC *format,STGMEDIUM *medium,BOOL transfer) {
    const HRESULT valid=cache_format(format,FALSE);
    if(FAILED(valid))return valid;
    if(!medium)return E_POINTER;
    if(medium->tymed!=presentation_medium(format->cfFormat))return DV_E_TYMED;
    CacheEntry *entry=&package->presentations[presentation_index(format->dwAspect,format->cfFormat)];
    if(!entry->connection)return OLE_E_BLANK;
    CachedPicture replacement={0};
    const HRESULT hr=picture_from_medium(medium,&replacement);
    if(FAILED(hr))return hr;
    const DWORD aspect=format->dwAspect;
    const CachedPicture *old=&entry->picture;
    const BOOL changed=!old->data || old->size!=replacement.size || old->width!=replacement.width ||
                       old->height!=replacement.height || memcmp(old->data,replacement.data,replacement.size);
    if(changed){
        clear_picture(&entry->picture);
        entry->picture=replacement;
        entry->evicted=FALSE;
        package->cache_dirty=TRUE;
    }else clear_picture(&replacement);
    if(transfer)ReleaseStgMedium(medium);
    if(changed)notify_cache_change(package,aspect);
    return S_OK;
}

static HRESULT WINAPI cache_add(IOleCache2 *self,FORMATETC *format,DWORD flags,DWORD *connection) {
    if(!connection)return E_POINTER;
    *connection=0;
    const HRESULT hr=cache_format(format,TRUE);
    if(FAILED(hr))return hr;
    if(flags&~(ADVF_NODATA|ADVF_PRIMEFIRST|ADVF_ONLYONCE|ADVFCACHE_NOHANDLER|ADVFCACHE_FORCEBUILTIN|ADVFCACHE_ONSAVE))
        return E_INVALIDARG;
    Package *package=OWNER(self,cache);
    if(!package->storage && !package->standalone)return CO_E_NOTINITIALIZED;
    const CLIPFORMAT fixed=static_presentation(package);
    const CLIPFORMAT explicit_type=normal_format(format->cfFormat);
    const CLIPFORMAT type=explicit_type?explicit_type:fixed?fixed:CF_METAFILEPICT;
    if(fixed && (format->dwAspect!=DVASPECT_CONTENT || type!=fixed))return OLE_E_STATIC;
    const unsigned index=presentation_index(format->dwAspect,type);
    CacheEntry *entry=&package->presentations[index];
    const BOOL existed=entry->connection!=0;
    const DWORD old_flags=entry->flags;
    if(!existed){
        if(package->next_connection==MAXDWORD)return E_UNEXPECTED;
        entry->connection=++package->next_connection;
    }
    entry->flags=flags;
    const DWORD cookie=entry->connection;
    if(!existed || old_flags!=flags){
        const HRESULT linked=refresh_cache_link(package,index);
        if(FAILED(linked)){
            if(entry->connection==cookie && entry->flags==flags){
                entry->flags=old_flags;
                if(!existed)entry->connection=0;
                (void)refresh_cache_link(package,index);
            }
            return linked;
        }
        if(entry->connection!=cookie)return OLE_E_NOCONNECTION;
        if(entry->picture.data || entry->evicted)package->cache_dirty=TRUE;
    }
    *connection=cookie;
    return existed?CACHE_S_SAMECACHE:S_OK;
}

static HRESULT WINAPI cache_remove(IOleCache2 *self,DWORD connection) {
    if(!connection)return OLE_E_NOCONNECTION;
    Package *package=OWNER(self,cache);
    for(unsigned index=0;index<presentation_slots;++index){
        CacheEntry *entry=&package->presentations[index];
        if(entry->connection!=connection)continue;
        const BOOL filled=entry->picture.data!=NULL || entry->evicted;
        clear_picture(&entry->picture);
        *entry=(CacheEntry){0};
        (void)refresh_cache_link(package,index);
        if(filled){
            package->cache_dirty=TRUE;
            notify_cache_change(package,presentation_aspect(index));
        }
        return S_OK;
    }
    return OLE_E_NOCONNECTION;
}

typedef struct CacheEnumerator {
    IEnumSTATDATA iface;
    LONG refs;
    ULONG count,cursor;
    STATDATA entries[presentation_slots];
} CacheEnumerator;

static ULONG WINAPI cache_enum_retain(IEnumSTATDATA *self) {
    return (ULONG)InterlockedIncrement(&((CacheEnumerator *)self)->refs);
}
static ULONG WINAPI cache_enum_release(IEnumSTATDATA *self) {
    const ULONG refs=(ULONG)InterlockedDecrement(&((CacheEnumerator *)self)->refs);
    if(!refs){deallocate(self);InterlockedDecrement(&objects);}
    return refs;
}
static HRESULT WINAPI cache_enum_query(IEnumSTATDATA *self,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if(!IsEqualIID(iid,&IID_IUnknown) && !IsEqualIID(iid,&IID_IEnumSTATDATA))return E_NOINTERFACE;
    *out=self;
    cache_enum_retain(self);
    return S_OK;
}
static HRESULT WINAPI cache_enum_next(IEnumSTATDATA *self,ULONG count,STATDATA *out,ULONG *fetched) {
    if(fetched)*fetched=0;
    if(!count)return S_OK;
    if(!out || (!fetched && count!=1))return E_POINTER;
    CacheEnumerator *enumeration=(CacheEnumerator *)self;
    const ULONG remaining=enumeration->count-enumeration->cursor;
    const ULONG take=count<remaining?count:remaining;
    for(ULONG i=0;i<take;++i)out[i]=enumeration->entries[enumeration->cursor++];
    if(fetched)*fetched=take;
    return take==count?S_OK:S_FALSE;
}
static HRESULT WINAPI cache_enum_skip(IEnumSTATDATA *self,ULONG count) {
    CacheEnumerator *enumeration=(CacheEnumerator *)self;
    const ULONG remaining=enumeration->count-enumeration->cursor;
    const ULONG take=count<remaining?count:remaining;
    enumeration->cursor+=take;
    return take==count?S_OK:S_FALSE;
}
static HRESULT WINAPI cache_enum_reset(IEnumSTATDATA *self) {
    ((CacheEnumerator *)self)->cursor=0;
    return S_OK;
}
static HRESULT WINAPI cache_enum_clone(IEnumSTATDATA *self,IEnumSTATDATA **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    CacheEnumerator *copy=allocate(sizeof(*copy));
    if(!copy)return E_OUTOFMEMORY;
    *copy=*(CacheEnumerator *)self;
    copy->refs=1;
    InterlockedIncrement(&objects);
    *out=&copy->iface;
    return S_OK;
}
static IEnumSTATDATAVtbl cache_enum_methods={cache_enum_query,cache_enum_retain,cache_enum_release,
    cache_enum_next,cache_enum_skip,cache_enum_reset,cache_enum_clone};

static HRESULT WINAPI cache_enumerate(IOleCache2 *self,IEnumSTATDATA **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    CacheEnumerator *enumeration=allocate(sizeof(*enumeration));
    if(!enumeration)return E_OUTOFMEMORY;
    enumeration->iface.lpVtbl=&cache_enum_methods;
    enumeration->refs=1;
    InterlockedIncrement(&objects);
    const Package *package=OWNER(self,cache);
    for(unsigned index=0;index<presentation_slots;++index){
        const CacheEntry *entry=&package->presentations[index];
        if(!entry->connection)continue;
        STATDATA *row=&enumeration->entries[enumeration->count++];
        row->formatetc=presentation_format(index);
        row->advf=entry->flags;
        row->dwConnection=entry->connection;
    }
    *out=&enumeration->iface;
    return S_OK;
}

static BOOL update_entry(const CacheEntry *entry,DWORD flags) {
    const BOOL blank=!entry->picture.data && !entry->evicted;
    if(flags&UPDFCACHE_ONLYIFBLANK)return blank;
    if(blank && (flags&UPDFCACHE_IFBLANK))return TRUE;
    if(entry->flags&ADVF_NODATA)return (flags&UPDFCACHE_NODATACACHE)!=0;
    if(entry->flags&ADVFCACHE_ONSAVE)return (flags&(UPDFCACHE_ONSAVECACHE|UPDFCACHE_ONSTOPCACHE))!=0;
    return (flags&UPDFCACHE_NORMALCACHE)!=0;
}

static HRESULT update_presentations(Package *package,IDataObject *data,DWORD flags) {
    if(!data)return OLE_E_NOTRUNNING;
    if(flags==UPDFCACHE_ALLBUTNODATACACHE)
        flags=UPDFCACHE_ONSAVECACHE|UPDFCACHE_ONSTOPCACHE|UPDFCACHE_NORMALCACHE;
    unsigned updated=0,attempted=0,registered=0;
    HRESULT failure=CACHE_E_NOCACHE_UPDATED;
    IDataObject_AddRef(data);
    for(unsigned index=0;index<presentation_slots;++index){
        CacheEntry *entry=&package->presentations[index];
        const DWORD connection=entry->connection;
        const unsigned bit=1U<<index;
        if(!connection)continue;
        ++registered;
        if((package->updating_cache&bit) || !update_entry(entry,flags))continue;
        ++attempted;
        FORMATETC format=presentation_format(index);
        STGMEDIUM medium={0};
        package->updating_cache|=bit;
        HRESULT hr=IDataObject_GetData(data,&format,&medium);
        if(format.cfFormat==CF_DIB && (hr==DV_E_FORMATETC || hr==DV_E_CLIPFORMAT || hr==DV_E_TYMED)){
            format.cfFormat=CF_BITMAP;format.tymed=TYMED_GDI;
            hr=IDataObject_GetData(data,&format,&medium);
        }
        if(SUCCEEDED(hr)){
            hr=entry->connection==connection?cache_store(package,&format,&medium,FALSE):OLE_E_NOCONNECTION;
            ReleaseStgMedium(&medium);
        }
        if(SUCCEEDED(hr))++updated;
        else if(hr==E_OUTOFMEMORY || hr==OLE_E_NOTRUNNING)failure=hr;
        package->updating_cache&=~bit;
    }
    IDataObject_Release(data);
    if(!registered && package->standalone)return S_OK;
    if(!updated)return failure;
    return updated==attempted?S_OK:CACHE_S_SOMECACHES_NOTUPDATED;
}
static HRESULT WINAPI cache_init(IOleCache2 *self,IDataObject *data) {
    if(!data)return E_INVALIDARG;
    return update_presentations(OWNER(self,cache),data,UPDFCACHE_ALLBUTNODATACACHE);
}
static HRESULT WINAPI cache_set(IOleCache2 *self,FORMATETC *format,STGMEDIUM *medium,BOOL transfer) {
    return cache_store(OWNER(self,cache),format,medium,transfer);
}

// OLEPresentationStream 在 40 位元組標頭後放標準呈現資料；實體寬高使用 HIMETRIC。
enum { presentation_streams=1000, stream_bitmap_size=(presentation_streams+7)/8 };
typedef struct PresentationDirectory {
    BYTE used[stream_bitmap_size],matches[presentation_slots][stream_bitmap_size];
    unsigned first[presentation_slots];
} PresentationDirectory;
typedef struct PresentationHeader {
    unsigned index;
    DWORD flags,size;
    LONG width,height;
} PresentationHeader;

static void stream_name(unsigned id,WCHAR name[12]) {
    memcpy(name,L"\2OlePres000",12*sizeof(WCHAR));
    name[8]=(WCHAR)(L'0'+id/100);
    name[9]=(WCHAR)(L'0'+id/10%10);
    name[10]=(WCHAR)(L'0'+id%10);
}
static unsigned presentation_id(const WCHAR *name) {
    if(!name || lstrlenW(name)!=11 || CompareStringOrdinal(name,8,L"\2OlePres",8,TRUE)!=CSTR_EQUAL)
        return presentation_streams;
    unsigned id=0;
    for(unsigned i=8;i<11;++i){
        if(name[i]<L'0' || name[i]>L'9')return presentation_streams;
        id=id*10+(unsigned)(name[i]-L'0');
    }
    return id;
}
static BOOL stream_marked(const BYTE *map,unsigned id) {return (map[id/8]&(1U<<(id%8)))!=0;}
static void mark_stream(BYTE *map,unsigned id) {map[id/8]|=(BYTE)(1U<<(id%8));}

static void init_presentation_directory(PresentationDirectory *dir) {
    memset(dir,0,sizeof(*dir));
    for(unsigned i=0;i<presentation_slots;++i)dir->first[i]=presentation_streams;
}

static BOOL read_presentation_header(IStream *stream,ULONGLONG total,PresentationHeader *out) {
    BYTE header[40];
    ULONG received=0;
    if(FAILED(IStream_Read(stream,header,sizeof header,&received)) || received!=sizeof header)return FALSE;
    const DWORD marker=get32(header),format=get32(header+4),aspect=get32(header+12),size=get32(header+36);
    const LONG width=(LONG)get32(header+28),height=(LONG)get32(header+32);
    if((marker!=0xffffffffU && marker!=0xfffffffeU) || format>0xffff || format==CF_BITMAP ||
       get32(header+8)!=4 || !image_aspect(aspect) || get32(header+16)!=0xffffffffU ||
       width<=0 || height<=0 || size<12 || size>native_limit || total<sizeof header+(ULONGLONG)size)return FALSE;
    const unsigned index=presentation_index(aspect,(CLIPFORMAT)format);
    if(index>=presentation_slots)return FALSE;
    *out=(PresentationHeader){index,get32(header+20),size,width,height};
    return TRUE;
}

static BOOL stored_picture(const PresentationHeader *header,const BYTE *bytes) {
    const CLIPFORMAT format=presentation_type(header->index);
    if(format==CF_DIB){
        PackedDib layout;
        return packed_dib(bytes,header->size,&layout);
    }
    if(format==CF_ENHMETAFILE){
        HENHMETAFILE meta=SetEnhMetaFileBits(header->size,bytes);
        return meta && DeleteEnhMetaFile(meta);
    }
    HMETAFILE meta=SetMetaFileBitsEx(header->size,bytes);
    return meta && DeleteMetaFile(meta);
}

static HRESULT scan_presentations(IStorage *storage,PresentationDirectory *dir,CacheEntry *loaded) {
    IEnumSTATSTG *enumeration=NULL;
    HRESULT hr=IStorage_EnumElements(storage,0,NULL,0,&enumeration);
    if(FAILED(hr))return hr;
    STATSTG item={0};
    while((hr=IEnumSTATSTG_Next(enumeration,1,&item,NULL))==S_OK){
        const unsigned id=presentation_id(item.pwcsName);
        if(id<presentation_streams){
            mark_stream(dir->used,id);
            if(item.type==STGTY_STREAM){
                IStream *stream=NULL;
                if(SUCCEEDED(IStorage_OpenStream(storage,item.pwcsName,NULL,STGM_READ|STGM_SHARE_EXCLUSIVE,0,&stream))){
                    PresentationHeader entry;
                    if(read_presentation_header(stream,item.cbSize.QuadPart,&entry)){
                        BOOL usable=TRUE;
                        if(loaded && id<dir->first[entry.index]){
                            BYTE *bytes=allocate(entry.size);
                            if(!bytes){
                                IStream_Release(stream);
                                CoTaskMemFree(item.pwcsName);
                                hr=E_OUTOFMEMORY;
                                break;
                            }
                            ULONG received=0;
                            if(SUCCEEDED(IStream_Read(stream,bytes,entry.size,&received)) && received==entry.size &&
                               stored_picture(&entry,bytes)){
                                CacheEntry *target=&loaded[entry.index];
                                clear_picture(&target->picture);
                                target->flags=entry.flags;
                                target->picture=(CachedPicture){bytes,entry.size,entry.width,entry.height,presentation_type(entry.index)};
                            }else{deallocate(bytes);usable=FALSE;}
                        }
                        if(usable){
                            mark_stream(dir->matches[entry.index],id);
                            if(id<dir->first[entry.index])dir->first[entry.index]=id;
                        }
                    }
                    IStream_Release(stream);
                }
            }
        }
        CoTaskMemFree(item.pwcsName);
    }
    IEnumSTATSTG_Release(enumeration);
    return FAILED(hr)?hr:S_OK;
}

static HRESULT read_presentations(IStorage *storage,CLIPFORMAT fixed,CacheEntry *loaded) {
    PresentationDirectory dir;
    init_presentation_directory(&dir);
    HRESULT hr=scan_presentations(storage,&dir,loaded);
    if(FAILED(hr) || !fixed)return hr;
    const unsigned index=presentation_index(DVASPECT_CONTENT,fixed);
    for(unsigned i=0;i<presentation_slots;++i){
        if(i==index)continue;
        clear_picture(&loaded[i].picture);
        loaded[i]=(CacheEntry){0};
    }
    hr=load_static_contents(storage,fixed,&loaded[index].picture);
    return hr==S_FALSE?S_OK:hr;
}

static HRESULT load_presentations(Package *package,IStorage *storage,CLIPFORMAT fixed) {
    CacheEntry loaded[presentation_slots]={0};
    HRESULT hr=read_presentations(storage,fixed,loaded);
    for(unsigned i=0;i<presentation_slots;++i){
        if(FAILED(hr)){clear_picture(&loaded[i].picture);continue;}
        clear_picture(&package->presentations[i].picture);
        if(loaded[i].picture.data)loaded[i].connection=++package->next_connection;
        package->presentations[i]=loaded[i];
    }
    if(SUCCEEDED(hr))package->cache_dirty=FALSE;
    return hr;
}

static HRESULT ensure_presentations(Package *package) {
    BOOL evicted=FALSE;
    for(unsigned i=0;i<presentation_slots;++i)if(package->presentations[i].evicted){evicted=TRUE;break;}
    if(!evicted)return S_OK;
    if(!package->storage)return OLE_E_NOSTORAGE;
    CacheEntry loaded[presentation_slots]={0};
    const HRESULT hr=read_presentations(package->storage,static_presentation(package),loaded);
    for(unsigned i=0;i<presentation_slots;++i){
        CacheEntry *entry=&package->presentations[i];
        if(FAILED(hr) || !entry->evicted){clear_picture(&loaded[i].picture);continue;}
        entry->picture=loaded[i].picture;
        entry->evicted=FALSE;
    }
    return hr;
}

static HRESULT write_stream_bytes(IStream *stream,const void *data,ULONG size) {
    ULONG written=0;
    const HRESULT hr=IStream_Write(stream,data,size,&written);
    if(FAILED(hr))return hr;
    return written==size?S_OK:STG_E_MEDIUMFULL;
}
static HRESULT write_presentation(IStorage *storage,unsigned id,unsigned index,const CacheEntry *entry) {
    WCHAR name[12];
    stream_name(id,name);
    IStream *stream=NULL;
    HRESULT hr=IStorage_CreateStream(storage,name,STGM_CREATE|STGM_WRITE|STGM_SHARE_EXCLUSIVE,0,0,&stream);
    if(FAILED(hr))return hr;
    const CachedPicture *picture=&entry->picture;
    const DWORD header[]={0xffffffffU,picture->format,4,presentation_aspect(index),0xffffffffU,entry->flags,0,
                          (DWORD)picture->width,(DWORD)picture->height,picture->size};
    static const BYTE reserved[18]={0};
    hr=write_stream_bytes(stream,header,sizeof header);
    if(SUCCEEDED(hr))hr=write_stream_bytes(stream,picture->data,picture->size);
    if(SUCCEEDED(hr) && picture->format==CF_METAFILEPICT)hr=write_stream_bytes(stream,reserved,sizeof reserved);
    IStream_Release(stream);
    return hr;
}

static HRESULT save_presentations(Package *package,IStorage *storage) {
    HRESULT hr=ensure_presentations(package);
    if(FAILED(hr))return hr;
    PresentationDirectory dir;
    init_presentation_directory(&dir);
    hr=scan_presentations(storage,&dir,NULL);
    if(FAILED(hr))return hr;
    const CLIPFORMAT fixed=static_presentation(package);
    if(fixed){
        hr=write_static_contents(storage,&package->presentations[presentation_index(DVASPECT_CONTENT,fixed)].picture);
        if(FAILED(hr))return hr;
    }
    for(unsigned index=0;index<presentation_slots;++index){
        const CacheEntry *entry=&package->presentations[index];
        unsigned id=presentation_streams;
        if(!fixed && entry->picture.data){
            id=dir.first[index];
            if(id==presentation_streams){
                for(id=0;id<presentation_streams && stream_marked(dir.used,id);++id){}
                if(id==presentation_streams)return STG_E_MEDIUMFULL;
            }
            hr=write_presentation(storage,id,index,entry);
            if(FAILED(hr))return hr;
            mark_stream(dir.used,id);
        }
        for(unsigned old=0;old<presentation_streams;++old){
            if(old==id || !stream_marked(dir.matches[index],old))continue;
            WCHAR name[12];
            stream_name(old,name);
            hr=IStorage_DestroyElement(storage,name);
            if(FAILED(hr))return hr;
        }
    }
    return S_OK;
}
