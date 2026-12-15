typedef struct { BYTE *data; DWORD size,capacity; } PropertyBuffer;
static void write_u32(BYTE *p,DWORD n)
{
    for(unsigned i=0;i<4;++i)p[i]=(BYTE)(n>>(8*i));
}
static HRESULT grow_buffer(PropertyBuffer *buffer,DWORD extra,BYTE **result)
{
    if(extra>MAXDWORD-buffer->size)return STG_E_MEDIUMFULL;
    const DWORD size=buffer->size+extra;
    if(size>buffer->capacity){
        DWORD capacity=buffer->capacity>MAXDWORD/2?MAXDWORD:buffer->capacity*2;
        if(capacity<64)capacity=64;
        if(capacity<size)capacity=size;
        BYTE *grown=CoTaskMemRealloc(buffer->data,capacity);
        if(!grown)return E_OUTOFMEMORY;
        buffer->data=grown;buffer->capacity=capacity;
    }
    *result=buffer->data+buffer->size;buffer->size=size;return S_OK;
}
static void copy_bytes(BYTE *out,const BYTE *data,DWORD bytes)
{
    for(DWORD i=0;i<bytes;++i)out[i]=data[i];
}
static HRESULT append_end(PropertyBuffer *buffer)
{
    BYTE *p;HRESULT hr=grow_buffer(buffer,4,&p);
    if(SUCCEEDED(hr))write_u32(p,0);
    return hr;
}
static HRESULT encode_list(const MemoryList *list,PropertyBuffer *buffer)
{
    const BYTE *previous=NULL;DWORD start=0;
    for(DWORD i=0;list && i<list->count;++i){
        const MemoryEntry *entry=list->cells[i].entry;
        const BYTE *format=entry->name?prop_named_format:(const BYTE *)&entry->key.fmtid;
        if(!entry->name && prop_bytes_equal(format,prop_named_format,16))return E_INVALIDARG;
        HRESULT hr;
        if(!previous || !prop_bytes_equal(previous,format,16)){
            if(previous){
                if(FAILED(hr=append_end(buffer)))return hr;
                write_u32(buffer->data+start,buffer->size-start);
            }
            BYTE *head;
            start=buffer->size;
            if(FAILED(hr=grow_buffer(buffer,24,&head)))return hr;
            write_u32(head,0);write_u32(head+4,0x53505331);copy_bytes(head+8,format,16);
            previous=format;
        }
        SERIALIZEDPROPERTYVALUE *encoded=NULL;ULONG n=0;
        hr=StgSerializePropVariant(&entry->value,&encoded,&n);
        if(FAILED(hr))return hr;
        DWORD name_bytes=0;
        if(entry->name){
            const UINT units=SysStringLen(entry->name);
            if(units>=MAXDWORD/2){CoTaskMemFree(encoded);return STG_E_MEDIUMFULL;}
            name_bytes=2*(units+1);
        }
        if(name_bytes>MAXDWORD-9 || n>MAXDWORD-9-name_bytes){CoTaskMemFree(encoded);return STG_E_MEDIUMFULL;}
        BYTE *p;const DWORD size=9+name_bytes+n;
        hr=grow_buffer(buffer,size,&p);
        if(SUCCEEDED(hr)){
            write_u32(p,size);write_u32(p+4,entry->name?name_bytes:entry->key.pid);p[8]=0;
            if(name_bytes)copy_bytes(p+9,(const BYTE *)entry->name,name_bytes);
            copy_bytes(p+9+name_bytes,(const BYTE *)encoded,n);
        }
        CoTaskMemFree(encoded);
        if(FAILED(hr))return hr;
    }
    if(!previous)return S_OK;
    HRESULT hr=append_end(buffer);
    if(SUCCEEDED(hr)){write_u32(buffer->data+start,buffer->size-start);hr=append_end(buffer);}
    return hr;
}
static HRESULT count_entry(const StoredProperty *entry,void *context)
{
    (void)entry;
    ++*(DWORD *)context;return S_OK;
}
static HRESULT load_entry(const StoredProperty *item,void *context)
{
    MemoryList *list=context;
    MemoryEntry *entry=CoTaskMemAlloc(sizeof *entry);
    if(!entry)return E_OUTOFMEMORY;
    *entry=(MemoryEntry){.refs=1};
    if(item->name){
        const UINT length=item->name_bytes/2-1;
        entry->name=SysAllocStringLen(NULL,length);
        if(!entry->name){release_entry(entry);return E_OUTOFMEMORY;}
        for(UINT i=0;i<length;++i)entry->name[i]=prop_u16(item->name+2*i);
    }else{
        copy_bytes((BYTE *)&entry->key.fmtid,item->format,16);entry->key.pid=item->id;
    }
    DWORD at;
    if(locate(list,&entry->key,entry->name,&at)){release_entry(entry);return STG_E_INVALIDHEADER;}
    HRESULT hr=StgDeserializePropVariant((const SERIALIZEDPROPERTYVALUE *)item->value,item->value_bytes,&entry->value);
    if(FAILED(hr)){release_entry(entry);return hr;}
    for(DWORD i=list->count;i>at;--i)list->cells[i]=list->cells[i-1];
    list->cells[at]=(MemoryCell){entry,PSC_NORMAL};
    ++list->count;if(!entry->name)++list->numbered;
    return S_OK;
}
static HRESULT load_packet(MemoryStore *store,const BYTE *data,DWORD bytes)
{
    /* 先完整驗證及複製客體的封包，讀取失敗時保留原集合。 */
    DWORD count=0;
    HRESULT hr=visit_property_packet(data,bytes,count_entry,&count);
    if(FAILED(hr))return hr;
    MemoryList *next=NULL;
    if(count){
        next=new_list(count);
        if(!next)return E_OUTOFMEMORY;
        hr=visit_property_packet(data,bytes,load_entry,next);
        if(FAILED(hr)){release_list(next);return hr;}
    }
    AcquireSRWLockExclusive(&store->lock);
    MemoryList *old=store->list;store->list=next;store->dirty=FALSE;
    ReleaseSRWLockExclusive(&store->lock);
    release_list(old);return S_OK;
}
static HRESULT WINAPI persist_flags(IPersistSerializedPropStorage2 *p,PERSIST_SPROPSTORE_FLAGS flags)
{
    if((unsigned)flags&~(FPSPS_READONLY|FPSPS_TREAT_NEW_VALUES_AS_DIRTY))return E_INVALIDARG;
    MemoryStore *store=OWNER(p,persist);
    AcquireSRWLockExclusive(&store->lock);store->flags=(DWORD)flags;ReleaseSRWLockExclusive(&store->lock);
    return S_OK;
}
static HRESULT WINAPI persist_set(IPersistSerializedPropStorage2 *p,PCUSERIALIZEDPROPSTORAGE data,DWORD bytes)
{
    if(bytes && !data)return E_POINTER;
    /* 呼叫端可在配置器回呼時改寫緩衝區。只解析進入時的內容與長度。 */
    BYTE *copy=NULL;
    if(bytes){
        copy=CoTaskMemAlloc(bytes);
        if(!copy)return E_OUTOFMEMORY;
        copy_bytes(copy,(const BYTE *)data,bytes);
    }
    HRESULT hr=load_packet(OWNER(p,persist),copy,bytes);CoTaskMemFree(copy);return hr;
}
static HRESULT persist_output(MemoryStore *store,PropertyBuffer *buffer)
{
    MemoryList *list=snapshot(store);
    HRESULT hr=encode_list(list,buffer);release_list(list);return hr;
}
static HRESULT WINAPI persist_get(IPersistSerializedPropStorage2 *p,SERIALIZEDPROPSTORAGE **out,DWORD *size)
{
    if(!out || !size)return E_POINTER;
    *out=NULL;*size=0;
    PropertyBuffer buffer={0};HRESULT hr=persist_output(OWNER(p,persist),&buffer);
    if(SUCCEEDED(hr)){*out=(SERIALIZEDPROPSTORAGE *)buffer.data;*size=buffer.size;}
    else CoTaskMemFree(buffer.data);
    return hr;
}
static HRESULT WINAPI persist_size(IPersistSerializedPropStorage2 *p,DWORD *size)
{
    if(!size)return E_POINTER;
    *size=0;PropertyBuffer buffer={0};
    HRESULT hr=persist_output(OWNER(p,persist),&buffer);
    if(SUCCEEDED(hr))*size=buffer.size;
    CoTaskMemFree(buffer.data);return hr;
}
static HRESULT WINAPI persist_buffer(IPersistSerializedPropStorage2 *p,SERIALIZEDPROPSTORAGE *out,DWORD size,DWORD *written)
{
    if(!written || (size && !out))return E_POINTER;
    *written=0;PropertyBuffer buffer={0};
    HRESULT hr=persist_output(OWNER(p,persist),&buffer);
    if(SUCCEEDED(hr)){
        if(size<buffer.size)hr=HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        else{copy_bytes((BYTE *)out,buffer.data,buffer.size);*written=buffer.size;}
    }
    CoTaskMemFree(buffer.data);return hr;
}
static HRESULT WINAPI stream_class(IPersistStream *p,CLSID *id)
{
    (void)p;if(!id)return E_POINTER;*id=store_class;return S_OK;
}
static HRESULT WINAPI stream_dirty(IPersistStream *p)
{
    MemoryStore *store=OWNER(p,stream);
    AcquireSRWLockShared(&store->lock);const BOOL dirty=store->dirty;ReleaseSRWLockShared(&store->lock);
    return dirty?S_OK:S_FALSE;
}
static HRESULT WINAPI stream_load(IPersistStream *p,IStream *input)
{
    if(!input)return E_POINTER;
    DWORD size=0;ULONG got=0;
    HRESULT hr=IStream_Read(input,&size,4,&got);
    if(FAILED(hr) || got!=4)return FAILED(hr)?hr:STG_E_READFAULT;
    PropertyBuffer buffer={0};
    while(buffer.size<size){
        const DWORD remaining=size-buffer.size,n=remaining<65536?remaining:65536;
        BYTE *next;
        if(FAILED(hr=grow_buffer(&buffer,n,&next)))break;
        got=0;hr=IStream_Read(input,next,n,&got);
        if(FAILED(hr) || !got || got>n){if(SUCCEEDED(hr))hr=STG_E_READFAULT;break;}
        buffer.size-=n-got;
    }
    if(SUCCEEDED(hr))hr=load_packet(OWNER(p,stream),buffer.data,buffer.size);
    CoTaskMemFree(buffer.data);return hr;
}
static HRESULT stream_write(IStream *output,const void *data,DWORD size)
{
    const BYTE *source=data;
    while(size){
        ULONG written=0;
        HRESULT hr=IStream_Write(output,source,size,&written);
        if(FAILED(hr))return hr;
        if(!written || written>size)return STG_E_WRITEFAULT;
        size-=written;source+=written;
    }
    return S_OK;
}
static HRESULT WINAPI stream_save(IPersistStream *p,IStream *output,WINBOOL clear_dirty)
{
    if(!output)return E_POINTER;
    MemoryStore *store=OWNER(p,stream);
    MemoryList *list=snapshot(store);PropertyBuffer buffer={0};
    HRESULT hr=encode_list(list,&buffer);
    if(SUCCEEDED(hr))hr=stream_write(output,&buffer.size,4);
    if(SUCCEEDED(hr))hr=stream_write(output,buffer.data,buffer.size);
    if(SUCCEEDED(hr) && clear_dirty){
        AcquireSRWLockExclusive(&store->lock);
        if(list==store->list)store->dirty=FALSE;
        ReleaseSRWLockExclusive(&store->lock);
    }
    release_list(list);CoTaskMemFree(buffer.data);return hr;
}
static HRESULT WINAPI stream_max(IPersistStream *p,ULARGE_INTEGER *size)
{
    if(!size)return E_POINTER;
    MemoryStore *store=OWNER(p,stream);DWORD bytes=0;
    HRESULT hr=persist_size(&store->persist,&bytes);
    if(SUCCEEDED(hr))size->QuadPart=4+(ULONGLONG)bytes;
    return hr;
}
static HRESULT WINAPI bag_read(IPropertyBag *p,LPCOLESTR name,VARIANT *out,IErrorLog *log)
{
    (void)log;if(!name || !out)return E_POINTER;
    PROPVARIANT value={0};
    HRESULT hr=get_entry(OWNER(p,bag),NULL,name,&value,NULL);
    if(SUCCEEDED(hr) && value.vt==VT_EMPTY)hr=E_INVALIDARG;
    VARIANT converted={0};
    if(SUCCEEDED(hr))hr=PropVariantToVariant(&value,&converted);
    if(SUCCEEDED(hr) && out->vt!=VT_EMPTY && out->vt!=converted.vt)hr=VariantChangeType(&converted,&converted,0,out->vt);
    if(SUCCEEDED(hr)){
        hr=VariantClear(out);
        if(SUCCEEDED(hr)){*out=converted;converted.vt=VT_EMPTY;}
    }
    VariantClear(&converted);PropVariantClear(&value);
    return hr;
}
static HRESULT WINAPI bag_write(IPropertyBag *p,LPCOLESTR name,VARIANT *input)
{
    if(!name || !input)return E_POINTER;
    PROPVARIANT value={0};
    HRESULT hr=VariantToPropVariant(input,&value);
    if(SUCCEEDED(hr))hr=set_entry(OWNER(p,bag),NULL,name,&value,PSC_NORMAL,FALSE);
    PropVariantClear(&value);return hr;
}
static const IPropertyStoreCacheVtbl cache_methods={cache_query,cache_add,cache_release,cache_count,cache_at,
    cache_get,cache_set,cache_commit,cache_get_state,cache_get_both,cache_set_state,cache_set_both};
static const INamedPropertyStoreVtbl named_methods={named_query,named_add,named_release,named_get,named_set,named_count,named_at};
static const IPersistSerializedPropStorage2Vtbl persist_methods={persist_query,persist_add,persist_release,persist_flags,
    persist_set,persist_get,persist_size,persist_buffer};
static const IPersistStreamVtbl stream_methods={stream_query,stream_add,stream_release,stream_class,stream_dirty,
    stream_load,stream_save,stream_max};
static const IPropertyBagVtbl bag_methods={bag_query,bag_add,bag_release,bag_read,bag_write};
__declspec(dllexport) HRESULT WINAPI GuestPSCreateMemoryPropertyStore(REFIID iid,void **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!iid)return E_POINTER;
    MemoryStore *store=CoTaskMemAlloc(sizeof *store);
    if(!store)return E_OUTOFMEMORY;
    *store=(MemoryStore){.cache={&cache_methods},.named={&named_methods},.persist={&persist_methods},
                         .stream={&stream_methods},.bag={&bag_methods},.refs=1};
    HRESULT hr=query_memory(store,iid,out);release_memory(store);return hr;
}
__declspec(dllexport) HRESULT WINAPI GuestMFCreatePropertyStore(IPropertyStore **out)
{
    return GuestPSCreateMemoryPropertyStore(&id_store,(void **)out);
}
__declspec(dllexport) HRESULT WINAPI GuestMFCreateNamedPropertyStore(INamedPropertyStore **out)
{
    return GuestPSCreateMemoryPropertyStore(&id_named,(void **)out);
}
// 只建立一次、之後共用的存放區（MF ASF 內容資訊每個串流的編碼設定）：*cell 為空時建立並以原子交換放入，傳回時加一個參照。
// 儲存格由呼叫端（宿主）持有一個參照，物件銷毀時放開。
__declspec(dllexport) HRESULT WINAPI GuestMFCachedPropertyStore(IPropertyStore **cell,IPropertyStore **out)
{
    if(!out)return E_POINTER;
    *out=NULL;if(!cell)return E_POINTER;
    IPropertyStore *store=(IPropertyStore *)InterlockedCompareExchangePointer((void *volatile *)cell,NULL,NULL);
    if(!store){
        IPropertyStore *created=NULL;HRESULT hr=GuestMFCreatePropertyStore(&created);
        if(FAILED(hr))return hr;
        store=(IPropertyStore *)InterlockedCompareExchangePointer((void *volatile *)cell,created,NULL);
        if(store)IPropertyStore_Release(created);else store=created;
    }
    IPropertyStore_AddRef(store);*out=store;return S_OK;
}
