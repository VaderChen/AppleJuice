/* IStorage 的複合文件格式、目錄及交易交由 OLE。此介面只把以位移讀寫的
 * ILockBytes 對應到客體提供的 IStream，可在原串流內保留附件前綴。 */
typedef struct {
    ILockBytes iface;
    LONG references;
    IStream *cursor,*original;
    ULONGLONG start;
    CRITICAL_SECTION lock;
} MapiStorageBytes;

static const GUID storage_stream_id={0x0c,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID storage_bytes_id={0x0a,0,0,{0xc0,0,0,0,0,0,0,0x46}};

static BOOL storage_iid(REFIID iid,DWORD number){
    if(!iid || iid->Data1!=number || iid->Data2 || iid->Data3)return FALSE;
    for(unsigned i=0;i<8;++i)if(iid->Data4[i]!=storage_stream_id.Data4[i])return FALSE;
    return TRUE;
}
static ULONG WINAPI storage_bytes_addref(ILockBytes *iface){
    return InterlockedIncrement(&((MapiStorageBytes *)iface)->references);
}
static ULONG WINAPI storage_bytes_release(ILockBytes *iface){
    MapiStorageBytes *s=(MapiStorageBytes *)iface;
    ULONG n=InterlockedDecrement(&s->references);
    if(!n){
        s->cursor->lpVtbl->Release(s->cursor);
        if(s->original)s->original->lpVtbl->Release(s->original);
        DeleteCriticalSection(&s->lock);
        CoTaskMemFree(s);
    }
    return n;
}
static HRESULT WINAPI storage_bytes_query(ILockBytes *iface,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!storage_iid(iid,0) && !storage_iid(iid,storage_bytes_id.Data1))return E_NOINTERFACE;
    storage_bytes_addref(iface);
    *out=iface;
    return S_OK;
}
static HRESULT storage_position(const MapiStorageBytes *s,ULARGE_INTEGER pos,ULONGLONG length,ULARGE_INTEGER *at){
    if(pos.QuadPart>UINT64_MAX-s->start)return STG_E_INVALIDFUNCTION;
    at->QuadPart=s->start+pos.QuadPart;
    return length>UINT64_MAX-at->QuadPart?STG_E_INVALIDFUNCTION:S_OK;
}
static HRESULT storage_transfer(MapiStorageBytes *s,ULARGE_INTEGER pos,void *data,ULONG count,ULONG *done,BOOL writing){
    ULARGE_INTEGER at;
    if(done)*done=0;
    if(!data && count)return STG_E_INVALIDPOINTER;
    HRESULT hr=storage_position(s,pos,count,&at);
    if(FAILED(hr))return hr;
    LARGE_INTEGER offset={.QuadPart=(LONGLONG)at.QuadPart};
    IStream *stream=s->cursor;
    EnterCriticalSection(&s->lock);
    hr=stream->lpVtbl->Seek(stream,offset,STREAM_SEEK_SET,NULL);
    if(SUCCEEDED(hr)){
        hr=writing?stream->lpVtbl->Write(stream,data,count,done):stream->lpVtbl->Read(stream,data,count,done);
    }
    LeaveCriticalSection(&s->lock);
    return hr;
}
static HRESULT WINAPI storage_bytes_read(ILockBytes *iface,ULARGE_INTEGER pos,void *data,ULONG n,ULONG *done){
    return storage_transfer((MapiStorageBytes *)iface,pos,data,n,done,FALSE);
}
static HRESULT WINAPI storage_bytes_write(ILockBytes *iface,ULARGE_INTEGER pos,const void *data,ULONG n,ULONG *done){
    return storage_transfer((MapiStorageBytes *)iface,pos,(void *)data,n,done,TRUE);
}
static HRESULT WINAPI storage_bytes_flush(ILockBytes *iface){
    IStream *stream=((MapiStorageBytes *)iface)->cursor;
    return stream->lpVtbl->Commit(stream,STGC_DEFAULT);
}
static HRESULT WINAPI storage_bytes_resize(ILockBytes *iface,ULARGE_INTEGER length){
    MapiStorageBytes *s=(MapiStorageBytes *)iface;
    ULARGE_INTEGER size;
    HRESULT hr=storage_position(s,length,0,&size);
    if(FAILED(hr))return hr;
    EnterCriticalSection(&s->lock);
    hr=s->cursor->lpVtbl->SetSize(s->cursor,size);
    LeaveCriticalSection(&s->lock);
    return hr;
}
static HRESULT storage_lock_region(MapiStorageBytes *s,ULARGE_INTEGER pos,ULARGE_INTEGER length,DWORD kind,BOOL acquire){
    ULARGE_INTEGER at;
    HRESULT hr=storage_position(s,pos,length.QuadPart,&at);
    if(FAILED(hr))return hr;
    IStream *stream=s->cursor;
    return acquire?stream->lpVtbl->LockRegion(stream,at,length,kind):stream->lpVtbl->UnlockRegion(stream,at,length,kind);
}
static HRESULT WINAPI storage_bytes_lock(ILockBytes *iface,ULARGE_INTEGER pos,ULARGE_INTEGER n,DWORD kind){
    return storage_lock_region((MapiStorageBytes *)iface,pos,n,kind,TRUE);
}
static HRESULT WINAPI storage_bytes_unlock(ILockBytes *iface,ULARGE_INTEGER pos,ULARGE_INTEGER n,DWORD kind){
    return storage_lock_region((MapiStorageBytes *)iface,pos,n,kind,FALSE);
}
static HRESULT WINAPI storage_bytes_stat(ILockBytes *iface,STATSTG *info,DWORD flags){
    if(!info)return STG_E_INVALIDPOINTER;
    MapiStorageBytes *s=(MapiStorageBytes *)iface;
    IStream *stream=s->cursor;
    EnterCriticalSection(&s->lock);
    HRESULT hr=stream->lpVtbl->Stat(stream,info,flags);
    if(hr==E_NOTIMPL || hr==STG_E_INVALIDFUNCTION){
        /* 僅實作 Seek 的串流也可提供大小，並保留其原游標。 */
        LARGE_INTEGER zero={.QuadPart=0};
        ULARGE_INTEGER saved;
        *info=(STATSTG){0};
        hr=stream->lpVtbl->Seek(stream,zero,STREAM_SEEK_CUR,&saved);
        if(SUCCEEDED(hr)){
            hr=stream->lpVtbl->Seek(stream,zero,STREAM_SEEK_END,&info->cbSize);
            LARGE_INTEGER previous={.QuadPart=(LONGLONG)saved.QuadPart};
            HRESULT restore=stream->lpVtbl->Seek(stream,previous,STREAM_SEEK_SET,NULL);
            if(SUCCEEDED(hr))hr=restore;
        }
    }
    if(SUCCEEDED(hr)){
        info->type=STGTY_LOCKBYTES;
        info->cbSize.QuadPart=info->cbSize.QuadPart>s->start?info->cbSize.QuadPart-s->start:0;
    }
    LeaveCriticalSection(&s->lock);
    return hr;
}
static ILockBytesVtbl storage_bytes_vtable={
    storage_bytes_query,storage_bytes_addref,storage_bytes_release,storage_bytes_read,storage_bytes_write,
    storage_bytes_flush,storage_bytes_resize,storage_bytes_lock,storage_bytes_unlock,storage_bytes_stat
};
static HRESULT storage_from_stream(IUnknown *source,BOOL current,ILockBytes **out){
    IStream *stream=NULL;
    HRESULT hr=source->lpVtbl->QueryInterface(source,&storage_stream_id,(void **)&stream);
    if(FAILED(hr))return hr;
    ULARGE_INTEGER start={.QuadPart=0};
    if(current)hr=stream->lpVtbl->Seek(stream,(LARGE_INTEGER){.QuadPart=0},STREAM_SEEK_CUR,&start);
    if(FAILED(hr)){stream->lpVtbl->Release(stream);return hr;}
    MapiStorageBytes *s=CoTaskMemAlloc(sizeof(*s));
    if(!s){stream->lpVtbl->Release(stream);return E_OUTOFMEMORY;}
    *s=(MapiStorageBytes){.iface={&storage_bytes_vtable},.references=1,.cursor=stream,.start=start.QuadPart};
    if(!InitializeCriticalSectionAndSpinCount(&s->lock,0)){
        stream->lpVtbl->Release(stream);CoTaskMemFree(s);return E_OUTOFMEMORY;
    }
    IStream *clone=NULL;
    if(SUCCEEDED(stream->lpVtbl->Clone(stream,&clone)) && clone){s->cursor=clone;s->original=stream;}
    *out=&s->iface;
    return S_OK;
}
HRESULT WINAPI HrIStorageFromStream(IUnknown *source,REFIID iid,ULONG flags,IStorage **out){
    const ULONG current=0x10000000U;
    if(!out)return MAPI_E_INVALID_PARAMETER;
    *out=NULL;
    if(!source || (flags&~(current|STGM_CREATE|STGM_READWRITE)))return MAPI_E_INVALID_PARAMETER;
    ILockBytes *bytes=NULL;
    HRESULT hr;
    if(!iid || storage_iid(iid,storage_stream_id.Data1)){
        hr=storage_from_stream(source,(flags&current)!=0,&bytes);
    }else if(storage_iid(iid,storage_bytes_id.Data1)){
        hr=source->lpVtbl->QueryInterface(source,&storage_bytes_id,(void **)&bytes);
    }else return MAPI_E_INTERFACE_NOT_SUPPORTED;
    if(FAILED(hr))return hr;
    if(flags&STGM_CREATE)
        hr=StgCreateDocfileOnILockBytes(bytes,STGM_CREATE|STGM_READWRITE|STGM_SHARE_EXCLUSIVE,0,out);
    else
        hr=StgOpenStorageOnILockBytes(bytes,NULL,STGM_SHARE_EXCLUSIVE|(flags&STGM_READWRITE),NULL,0,out);
    bytes->lpVtbl->Release(bytes);
    return hr;
}
