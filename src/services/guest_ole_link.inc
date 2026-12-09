static const WCHAR ole_link_stream[]=L"\1Ole";

static void link_release_names(LinkState *source) {
    if(source->absolute)IMoniker_Release(source->absolute);
    if(source->relative)IMoniker_Release(source->relative);
    source->absolute=source->relative=NULL;
}
static HRESULT link_seek(IStream *stream,LONGLONG displacement,DWORD origin,ULONGLONG *position) {
    LARGE_INTEGER move;
    ULARGE_INTEGER actual;
    move.QuadPart=displacement;
    const HRESULT hr=IStream_Seek(stream,move,origin,position?&actual:NULL);
    if(SUCCEEDED(hr) && position)*position=actual.QuadPart;
    return hr;
}
static HRESULT link_read_moniker(IStream *stream,IMoniker **moniker) {
    *moniker=NULL;
    DWORD count=0;
    HRESULT hr=read_stream_bytes(stream,&count,sizeof count);
    if(FAILED(hr) || !count)return hr;
    if(count<sizeof(DWORD)+sizeof(CLSID) || count>native_limit)return STG_E_INVALIDHEADER;
    IStream *temporary=NULL;
    hr=CreateStreamOnHGlobal(NULL,TRUE,&temporary);
    if(FAILED(hr))return hr;
    ULARGE_INTEGER requested,read,written;
    requested.QuadPart=count-sizeof(DWORD);read.QuadPart=written.QuadPart=0;
    hr=IStream_CopyTo(stream,temporary,requested,&read,&written);
    if(SUCCEEDED(hr) && (read.QuadPart!=requested.QuadPart || written.QuadPart!=requested.QuadPart))hr=STG_E_INVALIDHEADER;
    if(SUCCEEDED(hr))hr=link_seek(temporary,0,STREAM_SEEK_SET,NULL);
    if(SUCCEEDED(hr))hr=OleLoadFromStream(temporary,&IID_IMoniker,(void **)moniker);
    IStream_Release(temporary);
    return hr;
}
static HRESULT link_write_moniker(IStream *stream,IMoniker *moniker) {
    DWORD count=0;
    if(!moniker)return write_stream_bytes(stream,&count,sizeof count);
    ULONGLONG start=0,end=0;
    HRESULT hr=link_seek(stream,0,STREAM_SEEK_CUR,&start);
    if(SUCCEEDED(hr))hr=write_stream_bytes(stream,&count,sizeof count);
    if(SUCCEEDED(hr))hr=OleSaveToStream((IPersistStream *)moniker,stream);
    if(SUCCEEDED(hr))hr=link_seek(stream,0,STREAM_SEEK_CUR,&end);
    if(FAILED(hr))return hr;
    if(end<start || end-start>native_limit)return STG_E_MEDIUMFULL;
    count=(DWORD)(end-start);
    hr=link_seek(stream,(LONGLONG)start,STREAM_SEEK_SET,NULL);
    if(SUCCEEDED(hr))hr=write_stream_bytes(stream,&count,sizeof count);
    return SUCCEEDED(hr)?link_seek(stream,(LONGLONG)end,STREAM_SEEK_SET,NULL):hr;
}

// \1Ole 保存連結定位與更新時間。呈現 stream 仍由共享快取獨立寫入。
static HRESULT link_read_storage(IStorage *storage,LinkState *source) {
    IStream *stream=NULL;
    HRESULT hr=IStorage_OpenStream(storage,ole_link_stream,NULL,STGM_READ|STGM_SHARE_EXCLUSIVE,0,&stream);
    if(FAILED(hr))return hr;
    STATSTG stat;
    hr=IStream_Stat(stream,&stat,STATFLAG_NONAME);
    DWORD header[5];
    if(SUCCEEDED(hr))hr=read_stream_bytes(stream,header,sizeof header);
    if(SUCCEEDED(hr) && (header[0]!=0x02000001 || !(header[1]&1) || header[3] || header[4]>native_limit ||
                         (header[4] && header[4]<sizeof(DWORD))))hr=STG_E_INVALIDHEADER;
    if(SUCCEEDED(hr) && header[4])hr=link_seek(stream,header[4]-sizeof(DWORD),STREAM_SEEK_CUR,NULL);
    if(SUCCEEDED(hr))hr=link_read_moniker(stream,&source->relative);
    if(SUCCEEDED(hr))hr=link_read_moniker(stream,&source->absolute);
    if(SUCCEEDED(hr) && !source->absolute)hr=STG_E_INVALIDHEADER;
    DWORD indicator=0,display_bytes=0;
    if(SUCCEEDED(hr))hr=read_stream_bytes(stream,&indicator,sizeof indicator);
    if(SUCCEEDED(hr) && indicator!=0xffffffffU)hr=STG_E_INVALIDHEADER;
    if(SUCCEEDED(hr))hr=read_stream_bytes(stream,&source->source_class,sizeof source->source_class);
    if(SUCCEEDED(hr))hr=read_stream_bytes(stream,&display_bytes,sizeof display_bytes);
    if(SUCCEEDED(hr)){
        const ULONGLONG skip=(ULONGLONG)display_bytes+sizeof(DWORD);
        ULONGLONG offset=0;
        hr=link_seek(stream,0,STREAM_SEEK_CUR,&offset);
        if(SUCCEEDED(hr)){
            if(offset>stat.cbSize.QuadPart || skip+3*sizeof(FILETIME)>stat.cbSize.QuadPart-offset)hr=STG_E_INVALIDHEADER;
            else hr=link_seek(stream,(LONGLONG)skip,STREAM_SEEK_CUR,NULL);
        }
    }
    if(SUCCEEDED(hr))hr=read_stream_bytes(stream,&source->local_update,sizeof(FILETIME));
    if(SUCCEEDED(hr))hr=read_stream_bytes(stream,&source->local_check,sizeof(FILETIME));
    if(SUCCEEDED(hr))hr=read_stream_bytes(stream,&source->remote_update,sizeof(FILETIME));
    IStream_Release(stream);
    if(FAILED(hr)){link_release_names(source);return hr;}
    source->enabled=TRUE;source->options=header[2]==OLEUPDATE_ONCALL?OLEUPDATE_ONCALL:OLEUPDATE_ALWAYS;
    return S_OK;
}
static HRESULT link_write_storage(DefaultHandler *handler,IStorage *storage) {
    const LinkState *source=&handler->source;
    if(!source->absolute)return OLE_E_CANT_GETMONIKER;
    IStream *stream=NULL;
    HRESULT hr=IStorage_CreateStream(storage,ole_link_stream,STGM_CREATE|STGM_WRITE|STGM_SHARE_EXCLUSIVE,0,0,&stream);
    if(FAILED(hr))return hr;
    const DWORD header[]={0x02000001,1,source->options,0,0},indicator=0xffffffffU;
    const DWORD reserved[]={0,0xffffffffU};
    const FILETIME times[]={source->local_update,source->local_check,source->remote_update};
    hr=write_stream_bytes(stream,header,sizeof header);
    if(SUCCEEDED(hr))hr=link_write_moniker(stream,source->relative);
    if(SUCCEEDED(hr))hr=link_write_moniker(stream,source->absolute);
    if(SUCCEEDED(hr))hr=write_stream_bytes(stream,&indicator,sizeof indicator);
    if(SUCCEEDED(hr))hr=write_stream_bytes(stream,&source->source_class,sizeof source->source_class);
    if(SUCCEEDED(hr))hr=write_stream_bytes(stream,reserved,sizeof reserved);
    if(SUCCEEDED(hr))hr=write_stream_bytes(stream,times,sizeof times);
    IStream_Release(stream);
    return hr;
}

static IMoniker *link_container_moniker(DefaultHandler *handler) {
    IMoniker *moniker=NULL;
    (void)object_moniker(&handler->cache->object,OLEGETMONIKER_ONLYIFTHERE,OLEWHICHMK_CONTAINER,&moniker);
    return moniker;
}
static IMoniker *link_resolve_name(DefaultHandler *handler) {
    LinkState *state=&handler->source;
    IMoniker *absolute=NULL;
    if(state->relative){
        IMoniker *container=link_container_moniker(handler);
        if(container){
            (void)IMoniker_ComposeWith(container,state->relative,FALSE,&absolute);
            IMoniker_Release(container);
        }
    }
    if(!absolute && state->absolute){
        absolute=state->absolute;
        IMoniker_AddRef(absolute);
    }
    return absolute;
}
static void link_replace_name(DefaultHandler *handler,IMoniker *moniker) {
    LinkState *state=&handler->source;
    IMoniker *relative=NULL;
    if(moniker){
        IMoniker_AddRef(moniker);
        IMoniker *container=link_container_moniker(handler);
        if(container){
            const HRESULT hr=IMoniker_RelativePathTo(container,moniker,&relative);
            if(hr!=S_OK && relative){IMoniker_Release(relative);relative=NULL;}
            IMoniker_Release(container);
        }
    }
    link_release_names(state);
    state->absolute=moniker;state->relative=relative;state->dirty=TRUE;
    if(handler->cache->advises)IOleAdviseHolder_SendOnRename(handler->cache->advises,moniker);
}
static void link_rename_source(DefaultHandler *handler,IMoniker *moniker) {
    if(moniker)link_replace_name(handler,moniker);
}
static HRESULT link_plain_file(IMoniker *moniker,IBindCtx *context,IOleObject **out) {
    WCHAR *path=NULL;
    HRESULT hr=IMoniker_GetDisplayName(moniker,context,NULL,&path);
    if(FAILED(hr))return hr;
    IPersistFile *file=NULL;
    hr=CoCreateInstance(&package_class,NULL,CLSCTX_INPROC_SERVER,&IID_IPersistFile,(void **)&file);
    if(SUCCEEDED(hr))hr=IPersistFile_Load(file,path,STGM_READ);
    if(SUCCEEDED(hr))hr=IPersistFile_QueryInterface(file,&IID_IOleObject,(void **)out);
    if(file)IPersistFile_Release(file);
    CoTaskMemFree(path);
    return hr;
}
static HRESULT link_bind_file(IMoniker *moniker,IBindCtx *context,IOleObject **out) {
    IStorage *storage=NULL;
    HRESULT hr=IMoniker_BindToStorage(moniker,context,NULL,&IID_IStorage,(void **)&storage);
    if(SUCCEEDED(hr) && storage){
        hr=OleLoad(storage,&IID_IOleObject,NULL,(void **)out);
        IStorage_Release(storage);
        return hr;
    }
    if(hr!=STG_E_FILEALREADYEXISTS && hr!=STG_E_INVALIDHEADER && hr!=STG_E_INVALIDFUNCTION && hr!=MK_E_NOSTORAGE)return hr;
    hr=IMoniker_BindToObject(moniker,context,NULL,&IID_IOleObject,(void **)out);
    if(hr==MK_E_INVALIDEXTENSION)hr=link_plain_file(moniker,context,out);
    return hr;
}
static HRESULT link_open_source(DefaultHandler *handler,IBindCtx *context,DWORD flags,BOOL only_running,IOleObject **out) {
    IMoniker *moniker=link_resolve_name(handler);
    if(!moniker)return OLE_E_CANT_GETMONIKER;
    IBindCtx *owned=NULL;
    HRESULT hr=context?S_OK:CreateBindCtx(0,&owned);
    if(owned){
        context=owned;
        BIND_OPTS options={sizeof options,0,STGM_READ|STGM_SHARE_DENY_WRITE,0};
        hr=IBindCtx_SetBindOptions(context,&options);
    }
    if(SUCCEEDED(hr)){
        DWORD system=0;
        (void)IMoniker_IsSystemMoniker(moniker,&system);
        const HRESULT running=only_running || system==MKSYS_FILEMONIKER
            ? IMoniker_IsRunning(moniker,context,NULL,NULL) : S_FALSE;
        if(only_running && running!=S_OK)hr=running;
        else if(system==MKSYS_FILEMONIKER && running!=S_OK)hr=link_bind_file(moniker,context,out);
        else hr=IMoniker_BindToObject(moniker,context,NULL,&IID_IOleObject,(void **)out);
    }
    if(SUCCEEDED(hr) && *out){
        CLSID actual;
        hr=IOleObject_GetUserClassID(*out,&actual);
        if(SUCCEEDED(hr)){
            LinkState *state=&handler->source;
            if(!IsEqualCLSID(&actual,&state->source_class)){
                if(!IsEqualCLSID(&state->source_class,&CLSID_NULL) && !(flags&OLELINKBIND_EVENIFCLASSDIFF))hr=OLE_E_CLASSDIFF;
                else{state->source_class=actual;state->dirty=TRUE;}
            }
        }
        if(FAILED(hr)){IOleObject_Release(*out);*out=NULL;}
    }
    if(owned)IBindCtx_Release(owned);
    IMoniker_Release(moniker);
    return hr;
}
static HRESULT link_time(DefaultHandler *handler,IBindCtx *context,FILETIME *out) {
    IMoniker *moniker=link_resolve_name(handler);
    if(!moniker)return OLE_E_CANT_GETMONIKER;
    IBindCtx *owned=NULL;
    HRESULT hr=context?S_OK:CreateBindCtx(0,&owned);
    if(SUCCEEDED(hr))hr=IMoniker_GetTimeOfLastChange(moniker,context?context:owned,NULL,out);
    if(owned)IBindCtx_Release(owned);
    IMoniker_Release(moniker);
    return hr;
}
static HRESULT link_is_current(DefaultHandler *handler) {
    FILETIME time;
    const HRESULT hr=link_time(handler,NULL,&time);
    if(FAILED(hr))return hr;
    const FILETIME *saved=&handler->source.remote_update;
    return (saved->dwLowDateTime || saved->dwHighDateTime) && !CompareFileTime(&time,saved)?S_OK:S_FALSE;
}
static HRESULT link_refresh(DefaultHandler *handler,IBindCtx *context) {
    const BOOL already_bound=handler->server!=NULL;
    HRESULT hr=handler_start_bound(handler,context,0,FALSE);
    if(FAILED(hr))return hr;
    hr=handler_refresh(handler,UPDFCACHE_ALLBUTNODATACACHE);
    if(SUCCEEDED(hr)){
        GetSystemTimeAsFileTime(&handler->source.local_update);
        handler->source.local_check=handler->source.local_update;
        FILETIME time;
        if(SUCCEEDED(link_time(handler,context,&time)))handler->source.remote_update=time;
        handler->source.dirty=TRUE;
    }
    if(!already_bound){
        handler->stopping=TRUE;
        handler_disconnect(handler);
        handler->stopping=FALSE;
    }
    return hr;
}

static HRESULT WINAPI handler_link_update_set(IOleLink *self,DWORD options) {
    if(options!=OLEUPDATE_ALWAYS && options!=OLEUPDATE_ONCALL)return E_INVALIDARG;
    DefaultHandler *handler=HANDLER_OWNER(self,link);
    if(handler->source.options==options)return S_OK;
    if(handler->server_data){
        if(options==OLEUPDATE_ALWAYS){
            const HRESULT hr=cache_on_run(&handler->cache->cache_control,handler->server_data);
            if(FAILED(hr))return hr;
        }else disconnect_running_cache(handler->cache);
    }
    handler->source.options=options;handler->source.dirty=TRUE;
    return S_OK;
}
static HRESULT WINAPI handler_link_update_get(IOleLink *self,DWORD *options) {
    if(!options)return E_POINTER;
    *options=HANDLER_OWNER(self,link)->source.options;
    return S_OK;
}
static HRESULT WINAPI handler_link_set(IOleLink *self,IMoniker *moniker,REFCLSID clsid) {
    if(!clsid)return E_INVALIDARG;
    DefaultHandler *handler=HANDLER_OWNER(self,link);
    const HRESULT hr=handler_close(&handler->object,OLECLOSE_NOSAVE);
    if(FAILED(hr))return hr;
    handler->source.source_class=*clsid;
    handler->source.remote_update=(FILETIME){0};
    link_replace_name(handler,moniker);
    return S_OK;
}
static HRESULT WINAPI handler_link_get(IOleLink *self,IMoniker **out) {
    if(!out)return E_POINTER;
    *out=link_resolve_name(HANDLER_OWNER(self,link));
    return *out?S_OK:MK_E_UNAVAILABLE;
}
static HRESULT WINAPI handler_link_name_set(IOleLink *self,LPCOLESTR name) {
    if(!name || !*name)return E_INVALIDARG;
    IBindCtx *context=NULL;
    HRESULT hr=CreateBindCtx(0,&context);
    if(FAILED(hr))return hr;
    ULONG count=0;
    IMoniker *moniker=NULL;
    hr=MkParseDisplayName(context,name,&count,&moniker);
    if(SUCCEEDED(hr) && name[count])hr=MK_E_SYNTAX;
    if(FAILED(hr) && name[0] && name[1]==L':'){
        if(moniker){IMoniker_Release(moniker);moniker=NULL;}
        hr=CreateFileMoniker(name,&moniker);
    }
    if(SUCCEEDED(hr))hr=handler_link_set(self,moniker,&CLSID_NULL);
    if(moniker)IMoniker_Release(moniker);
    IBindCtx_Release(context);
    return hr;
}
static HRESULT WINAPI handler_link_name_get(IOleLink *self,LPOLESTR *out) {
    if(!out)return E_POINTER;
    *out=NULL;
    IMoniker *moniker=NULL;
    HRESULT hr=handler_link_get(self,&moniker);
    if(FAILED(hr))return hr;
    IBindCtx *context=NULL;
    hr=CreateBindCtx(0,&context);
    if(SUCCEEDED(hr)){
        hr=IMoniker_GetDisplayName(moniker,context,NULL,out);
        IBindCtx_Release(context);
    }
    IMoniker_Release(moniker);
    return hr;
}
static HRESULT WINAPI handler_link_bind(IOleLink *self,DWORD flags,IBindCtx *context) {
    if(flags&~OLELINKBIND_EVENIFCLASSDIFF)return E_INVALIDARG;
    return handler_start_bound(HANDLER_OWNER(self,link),context,flags,FALSE);
}
static HRESULT WINAPI handler_link_bind_running(IOleLink *self) {
    return handler_start_bound(HANDLER_OWNER(self,link),NULL,0,TRUE);
}
static HRESULT WINAPI handler_link_bound(IOleLink *self,IUnknown **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    IOleObject *server=HANDLER_OWNER(self,link)->server;
    return server?IOleObject_QueryInterface(server,&IID_IUnknown,(void **)out):S_FALSE;
}
static HRESULT WINAPI handler_link_unbind(IOleLink *self) {
    DefaultHandler *handler=HANDLER_OWNER(self,link);
    return handler_close(&handler->object,OLECLOSE_NOSAVE);
}
static HRESULT WINAPI handler_link_update(IOleLink *self,IBindCtx *context) {
    return link_refresh(HANDLER_OWNER(self,link),context);
}
static IOleLinkVtbl handler_link_methods={handler_link_query,handler_link_retain,handler_link_release,
    handler_link_update_set,handler_link_update_get,handler_link_set,handler_link_get,handler_link_name_set,
    handler_link_name_get,handler_link_bind,handler_link_bind_running,handler_link_bound,handler_link_unbind,handler_link_update};

static BOOL link_source_format(DefaultHandler *handler,CLIPFORMAT format) {
    return handler->source.enabled && format && format==RegisterClipboardFormatW(L"Link Source");
}
static HRESULT link_check_format(DefaultHandler *handler,const FORMATETC *format) {
    if(format->lindex!=-1)return DV_E_LINDEX;
    if(format->ptd)return DV_E_DVTARGETDEVICE;
    if(format->dwAspect!=DVASPECT_CONTENT)return DV_E_DVASPECT;
    if(!(format->tymed&TYMED_ISTREAM))return DV_E_TYMED;
    return handler->source.absolute?S_OK:OLE_E_BLANK;
}
static HRESULT link_clipboard_stream(DefaultHandler *handler,IStream *stream) {
    IMoniker *moniker=link_resolve_name(handler);
    if(!moniker)return MK_E_UNAVAILABLE;
    HRESULT hr=link_seek(stream,0,STREAM_SEEK_SET,NULL);
    if(SUCCEEDED(hr))hr=OleSaveToStream((IPersistStream *)moniker,stream);
    IMoniker_Release(moniker);
    if(SUCCEEDED(hr))hr=WriteClassStm(stream,&handler->source.source_class);
    if(SUCCEEDED(hr)){
        ULARGE_INTEGER size;
        hr=link_seek(stream,0,STREAM_SEEK_CUR,&size.QuadPart);
        if(SUCCEEDED(hr))hr=IStream_SetSize(stream,size);
    }
    return SUCCEEDED(hr)?link_seek(stream,0,STREAM_SEEK_SET,NULL):hr;
}
