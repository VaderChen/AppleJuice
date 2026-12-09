#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <cguid.h>
#include <shlobj.h>
#include <limits.h>
#include <stddef.h>
#include "ole_package_class.h"

static const CLSID package_class={X64ARM_OLE_PACKAGE_CLASS,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const BYTE cache_factory_guid[16]=X64ARM_OLE_CACHE_FACTORY_GUID;
static const WCHAR native_stream[]=L"\1Ole10Native";
static const WCHAR package_type[]=L"OLE Package";
// 與引擎結構化儲存上限一致；封裝標頭和複合文件本身仍須佔用空間。
enum { native_limit=64*1024*1024, presentation_aspects=2, presentation_slots=6 };

typedef struct CachedPicture {
    BYTE *data;
    DWORD size;
    LONG width,height;
    CLIPFORMAT format;
} CachedPicture;
typedef struct CacheEntry {
    DWORD connection,flags;
    CachedPicture picture;
    BOOL evicted;
} CacheEntry;
typedef struct FrozenView {
    CachedPicture picture;
    DWORD key;
    BOOL pending_notification;
} FrozenView;
typedef struct CacheLink CacheLink;
typedef struct PackageActivation PackageActivation;

typedef struct Package {
    IUnknown inner;
    IUnknown *outer;
    IOleObject object;
    IPersistFile file;
    IPersistStorage persist;
    IDataObject data;
    IViewObject2 view;
    IOleCache2 cache;
    IOleCacheControl cache_control;
    CLSID class_id;
    LONG refs;
    BYTE *native;
    DWORD size;
    WCHAR *filename;
    IStorage *storage;
    IOleClientSite *site;
    IOleAdviseHolder *advises;
    IDataAdviseHolder *data_advises;
    IAdviseSink *view_advise;
    DWORD view_aspect,view_flags;
    DWORD next_connection;
    CacheEntry presentations[presentation_slots];
    IDataObject *running_source;
    CacheLink *cache_links[presentation_slots];
    unsigned updating_cache;
    BOOL cache_dirty,cache_transition;
    DWORD next_freeze;
    FrozenView frozen_views[presentation_aspects];
    IMoniker *monikers[3];
    PackageActivation *open_files;
    BOOL dirty,standalone,picture_object;
} Package;

static LONG objects, factory_refs, server_locks;
static IOleObjectVtbl object_methods;
static IPersistFileVtbl file_methods;
static IPersistStorageVtbl storage_methods;
static IDataObjectVtbl data_methods;
static IViewObject2Vtbl view_methods;
static IOleCache2Vtbl cache_methods;
static IOleCacheControlVtbl cache_control_methods;
#define OWNER(self,member) ((Package *)((char *)(self)-offsetof(Package,member)))

void *memcpy(void *out,const void *in,size_t n) {
    BYTE *dst=out;const BYTE *src=in;
    for(size_t i=0;i<n;++i)dst[i]=src[i];
    return out;
}
void *memset(void *out,int c,size_t n) {
    BYTE *dst=out;
    for(size_t i=0;i<n;++i)dst[i]=(BYTE)c;
    return out;
}
int memcmp(const void *left,const void *right,size_t n) {
    const BYTE *a=left,*b=right;
    for(size_t i=0;i<n;++i)if(a[i]!=b[i])return (int)a[i]-(int)b[i];
    return 0;
}
static void *allocate(SIZE_T size) {return HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,size);}
static void deallocate(void *ptr) {if(ptr)HeapFree(GetProcessHeap(),0,ptr);}
static void clear_picture(CachedPicture *picture) {
    deallocate(picture->data);
    *picture=(CachedPicture){0};
}
static HRESULT file_error(void) {DWORD error=GetLastError();return error?HRESULT_FROM_WIN32(error):E_FAIL;}
static DWORD get32(const BYTE *data) {
    return (DWORD)data[0]|((DWORD)data[1]<<8)|((DWORD)data[2]<<16)|((DWORD)data[3]<<24);
}
static BYTE *put32(BYTE *at,DWORD value) {
    for(unsigned i=0;i<4;++i)at[i]=(BYTE)(value>>(i*8));
    return at+4;
}
static BYTE *put_wide(BYTE *at,const WCHAR *text,DWORD count) {
    at=put32(at,count);
    for(DWORD i=0;i<count;++i){*at++=(BYTE)text[i];*at++=(BYTE)(text[i]>>8);}
    return at;
}
static BOOL skip_ansi(const BYTE **cursor,const BYTE *end) {
    const BYTE *at=*cursor;
    while(at!=end && *at)++at;
    if(at==end)return FALSE;
    *cursor=at+1;
    return TRUE;
}
typedef struct NativeLabel {
    const BYTE *ansi,*wide;
    DWORD ansi_size,wide_chars;
} NativeLabel;
typedef struct NativePayload {
    const BYTE *bytes;
    DWORD size;
} NativePayload;
// 驗證內嵌記錄，必要時取得其標籤的範圍。重存時保留原始位元組。
static BOOL parse_native(const BYTE *data,DWORD size,NativeLabel *label,NativePayload *contents) {
    if(size<4 || get32(data)!=size-4)return FALSE;
    const BYTE *at=data+4,*end=data+size;
    if(end-at<2 || at[0]!=2 || at[1])return FALSE;
    at+=2;
    const BYTE *ansi=at;
    if(!skip_ansi(&at,end))return FALSE;
    if(label)*label=(NativeLabel){.ansi=ansi,.ansi_size=(DWORD)(at-ansi-1)};
    if(!skip_ansi(&at,end) || end-at<8)return FALSE;
    const DWORD kind=get32(at),path_size=get32(at+4);
    at+=8;
    if((kind!=0x30000 && kind!=0) || !path_size || path_size>(DWORD)(end-at) || at[path_size-1])return FALSE;
    at+=path_size;
    if(end-at<4)return FALSE;
    const DWORD payload=get32(at);
    at+=4;
    if(payload>(DWORD)(end-at))return FALSE;
    if(contents)*contents=(NativePayload){at,payload};
    at+=payload;
    if(at==end || (end-at==2 && !at[0] && !at[1]))return TRUE;
    for(unsigned field=0;field<3;++field){
        if(end-at<4)return FALSE;
        const DWORD chars=get32(at);
        at+=4;
        if(chars>(DWORD)(end-at)/2)return FALSE;
        if(label && field==1){label->wide=at;label->wide_chars=chars;}
        at+=chars*2;
    }
    return at==end;
}
static void native_label_text(const NativeLabel *label,WCHAR *text,DWORD capacity) {
    if(label->wide_chars){
        const DWORD count=label->wide_chars<capacity-1?label->wide_chars:capacity-1;
        for(DWORD i=0;i<count;++i)text[i]=(WCHAR)(label->wide[i*2]|((unsigned)label->wide[i*2+1]<<8));
        text[count]=0;
    }else{
        const DWORD count=label->ansi_size<capacity-1?label->ansi_size:capacity-1;
        const int length=count?MultiByteToWideChar(CP_ACP,0,(const CHAR *)label->ansi,(int)count,text,(int)capacity-1):0;
        text[length]=0;
    }
}
static HRESULT input_path(const WCHAR *path,WCHAR **out) {
    const DWORD needed=GetFullPathNameW(path,0,NULL,NULL);
    if(!needed)return file_error();
    if(needed>32768)return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    WCHAR *full=allocate(needed*sizeof(WCHAR));
    if(!full)return E_OUTOFMEMORY;
    const DWORD actual=GetFullPathNameW(path,needed,full,NULL);
    if(!actual || actual>=needed){const HRESULT hr=actual?HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER):file_error();deallocate(full);return hr;}
    *out=full;
    return S_OK;
}
static HRESULT pack_file(HANDLE file,const WCHAR *path,BYTE **out,DWORD *size_out) {
    const WCHAR *label=path;
    for(const WCHAR *ch=path;*ch;++ch)if(*ch==L'\\' || *ch==L'/')label=ch+1;
    if(!*label)return STG_E_INVALIDNAME;
    const int path_bytes=WideCharToMultiByte(CP_ACP,0,path,-1,NULL,0,NULL,NULL);
    const int label_bytes=WideCharToMultiByte(CP_ACP,0,label,-1,NULL,0,NULL,NULL);
    if(!path_bytes || !label_bytes)return file_error();
    const DWORD path_chars=(DWORD)lstrlenW(path),label_chars=(DWORD)lstrlenW(label);
    LARGE_INTEGER file_size;
    if(!GetFileSizeEx(file,&file_size))return file_error();
    const DWORD metadata=30+(DWORD)path_bytes+(DWORD)label_bytes*2+(path_chars+label_chars*2)*2;
    if(file_size.QuadPart<0 || (ULONGLONG)file_size.QuadPart>native_limit-metadata)return STG_E_MEDIUMFULL;
    const DWORD payload=(DWORD)file_size.QuadPart,total=metadata+payload;
    BYTE *data=allocate(total);
    if(!data)return E_OUTOFMEMORY;
    BYTE *at=put32(data,total-4);
    *at++=2;*at++=0;
    if(!WideCharToMultiByte(CP_ACP,0,label,-1,(CHAR *)at,label_bytes,NULL,NULL))goto fail;
    at+=label_bytes;
    if(!WideCharToMultiByte(CP_ACP,0,path,-1,(CHAR *)at,path_bytes,NULL,NULL))goto fail;
    at+=path_bytes;
    at=put32(at,0x30000);
    // 暫存檔欄位只保存檔名。載入內嵌物件時不以原始路徑重新開檔。
    at=put32(at,(DWORD)label_bytes);
    if(!WideCharToMultiByte(CP_ACP,0,label,-1,(CHAR *)at,label_bytes,NULL,NULL))goto fail;
    at+=label_bytes;
    at=put32(at,payload);
    DWORD remaining=payload;
    while(remaining){
        DWORD done=0;
        if(!ReadFile(file,at,remaining>1024*1024?1024*1024:remaining,&done,NULL))goto fail;
        if(!done){deallocate(data);return STG_E_READFAULT;}
        remaining-=done;at+=done;
    }
    at=put_wide(at,label,label_chars);
    at=put_wide(at,label,label_chars);
    at=put_wide(at,path,path_chars);
    if(at!=data+total || !parse_native(data,total,NULL,NULL)){deallocate(data);return E_UNEXPECTED;}
    *out=data;*size_out=total;
    return S_OK;
fail: {
        const HRESULT hr=file_error();deallocate(data);return hr;
    }
}

static void set_storage(Package *package,IStorage *storage) {
    if(storage)IStorage_AddRef(storage);
    IStorage *old=package->storage;package->storage=storage;
    if(old)IStorage_Release(old);
}
static ULONG retain(Package *package) {return (ULONG)InterlockedIncrement(&package->refs);}
static void disconnect_running_cache(Package *package);
static void close_package_files(Package *package);
static ULONG release(Package *package) {
    const ULONG refs=(ULONG)InterlockedDecrement(&package->refs);
    if(!refs){
        disconnect_running_cache(package);
        close_package_files(package);
        if(package->site)IOleClientSite_Release(package->site);
        if(package->advises)IOleAdviseHolder_Release(package->advises);
        if(package->data_advises)IDataAdviseHolder_Release(package->data_advises);
        if(package->view_advise)IAdviseSink_Release(package->view_advise);
        for(unsigned i=0;i<presentation_slots;++i)clear_picture(&package->presentations[i].picture);
        for(unsigned i=0;i<presentation_aspects;++i)clear_picture(&package->frozen_views[i].picture);
        for(unsigned i=0;i<3;++i)if(package->monikers[i])IMoniker_Release(package->monikers[i]);
        set_storage(package,NULL);
        deallocate(package->native);deallocate(package->filename);deallocate(package);
        InterlockedDecrement(&objects);
    }
    return refs;
}
static HRESULT query(Package *package,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if(IsEqualIID(iid,&IID_IUnknown)){
        *out=package->standalone?(void *)&package->inner:(void *)&package->object;
        retain(package);
        return S_OK;
    }
    if((!package->standalone || package->picture_object) && IsEqualIID(iid,&IID_IOleObject))*out=&package->object;
    else if(IsEqualIID(iid,&IID_IPersistStorage) || IsEqualIID(iid,&IID_IPersist))*out=&package->persist;
    else if(!package->standalone && IsEqualIID(iid,&IID_IPersistFile))*out=&package->file;
    else if(IsEqualIID(iid,&IID_IDataObject))*out=&package->data;
    else if(IsEqualIID(iid,&IID_IViewObject2) || IsEqualIID(iid,&IID_IViewObject))*out=&package->view;
    else if(IsEqualIID(iid,&IID_IOleCache) || IsEqualIID(iid,&IID_IOleCache2))*out=&package->cache;
    else if(IsEqualIID(iid,&IID_IOleCacheControl))*out=&package->cache_control;
    else return E_NOINTERFACE;
    if(package->outer)IUnknown_AddRef(package->outer);
    else retain(package);
    return S_OK;
}
static HRESULT WINAPI inner_query(IUnknown *self,REFIID iid,void **out) {return query(OWNER(self,inner),iid,out);}
static ULONG WINAPI inner_retain(IUnknown *self) {return retain(OWNER(self,inner));}
static ULONG WINAPI inner_release(IUnknown *self) {return release(OWNER(self,inner));}
static IUnknownVtbl inner_methods={inner_query,inner_retain,inner_release};

static HRESULT controlling_query(Package *package,REFIID iid,void **out) {
    return package->outer?IUnknown_QueryInterface(package->outer,iid,out):query(package,iid,out);
}
static ULONG controlling_retain(Package *package) {
    return package->outer?IUnknown_AddRef(package->outer):retain(package);
}
static ULONG controlling_release(Package *package) {
    return package->outer?IUnknown_Release(package->outer):release(package);
}
#define PACKAGE_INTERFACE(name,type,member) \
    static HRESULT WINAPI name##_query(type *self,REFIID iid,void **out){return controlling_query(OWNER(self,member),iid,out);} \
    static ULONG WINAPI name##_retain(type *self){return controlling_retain(OWNER(self,member));} \
    static ULONG WINAPI name##_release(type *self){return controlling_release(OWNER(self,member));}
PACKAGE_INTERFACE(object,IOleObject,object)
PACKAGE_INTERFACE(file,IPersistFile,file)
PACKAGE_INTERFACE(storage,IPersistStorage,persist)
PACKAGE_INTERFACE(data,IDataObject,data)
PACKAGE_INTERFACE(view,IViewObject2,view)
PACKAGE_INTERFACE(cache,IOleCache2,cache)
PACKAGE_INTERFACE(cache_control,IOleCacheControl,cache_control)
#undef PACKAGE_INTERFACE

static unsigned aspect_index(DWORD aspect);
static void notify_view(Package *package) {
    IAdviseSink *sink=package->view_advise;
    if(!sink)return;
    const DWORD aspect=package->view_aspect;
    FrozenView *frozen=&package->frozen_views[aspect_index(aspect)];
    if(frozen->key){frozen->pending_notification=TRUE;return;}
    if(package->view_flags&ADVF_ONLYONCE)package->view_advise=NULL;
    else IAdviseSink_AddRef(sink);
    IAdviseSink_OnViewChange(sink,aspect,-1);
    IAdviseSink_Release(sink);
}
static void notify_payload(Package *package) {
    if(package->data_advises)IDataAdviseHolder_SendOnDataChange(package->data_advises,&package->data,0,0);
    notify_view(package);
}

static HRESULT load_presentations(Package *package,IStorage *storage,CLIPFORMAT fixed);
static HRESULT save_presentations(Package *package,IStorage *storage);
static HRESULT ensure_presentations(Package *package);
static HRESULT refresh_cache_for_save(Package *package);
static void init_static_presentation(Package *package);
static CLIPFORMAT static_picture_format(REFCLSID clsid);
static CLIPFORMAT static_presentation(const Package *package);
static const WCHAR *static_picture_type(CLIPFORMAT format);
static HRESULT get_class(const Package *package,CLSID *out) {if(!out)return E_POINTER;*out=package->class_id;return S_OK;}
static HRESULT WINAPI storage_class(IPersistStorage *self,CLSID *out) {return get_class(OWNER(self,persist),out);}
static HRESULT WINAPI file_class(IPersistFile *self,CLSID *out) {return get_class(OWNER(self,file),out);}
static HRESULT WINAPI storage_dirty(IPersistStorage *self) {
    const Package *package=OWNER(self,persist);
    return package->dirty || package->cache_dirty?S_OK:S_FALSE;
}
static HRESULT WINAPI file_dirty(IPersistFile *self) {return OWNER(self,file)->dirty?S_OK:S_FALSE;}

static HRESULT WINAPI file_load(IPersistFile *self,LPCOLESTR name,DWORD mode) {
    if(!name || !*name)return STG_E_INVALIDNAME;
    if((mode&3)==STGM_WRITE)return STG_E_ACCESSDENIED;
    WCHAR *full=NULL;
    HRESULT hr=input_path(name,&full);
    if(FAILED(hr))return hr;
    HANDLE input=CreateFileW(full,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    BYTE *data=NULL;DWORD size=0;
    if(input==INVALID_HANDLE_VALUE)hr=file_error();
    else{hr=pack_file(input,full,&data,&size);CloseHandle(input);}
    if(FAILED(hr)){deallocate(full);return hr;}
    Package *package=OWNER(self,file);
    deallocate(package->native);deallocate(package->filename);
    package->native=data;package->size=size;package->filename=full;package->dirty=TRUE;
    for(unsigned i=0;i<presentation_slots;++i){
        CacheEntry *entry=&package->presentations[i];
        if(!(entry->flags&ADVF_NODATA)){
            if(entry->picture.data || entry->evicted)package->cache_dirty=TRUE;
            clear_picture(&entry->picture);
            entry->evicted=FALSE;
        }
    }
    notify_payload(package);
    return S_OK;
}
static HRESULT WINAPI file_save(IPersistFile *self,LPCOLESTR name,BOOL remember) {
    (void)self;(void)name;(void)remember;return E_NOTIMPL;
}
static HRESULT WINAPI file_saved(IPersistFile *self,LPCOLESTR name) {(void)self;(void)name;return E_NOTIMPL;}
static HRESULT task_text(const WCHAR *source,WCHAR **out) {
    if(!out)return E_POINTER;
    const SIZE_T size=((SIZE_T)lstrlenW(source)+1)*sizeof(WCHAR);
    *out=CoTaskMemAlloc(size);
    if(!*out)return E_OUTOFMEMORY;
    memcpy(*out,source,size);
    return S_OK;
}
static HRESULT WINAPI file_current(IPersistFile *self,LPOLESTR *out) {
    const WCHAR *name=OWNER(self,file)->filename;
    const HRESULT hr=task_text(name?name:L"*.*",out);
    return FAILED(hr)?hr:name?S_OK:S_FALSE;
}
static HRESULT WINAPI storage_init(IPersistStorage *self,IStorage *storage) {
    if(!storage)return E_POINTER;
    Package *package=OWNER(self,persist);
    if(package->storage)return CO_E_ALREADYINITIALIZED;
    set_storage(package,storage);
    return S_OK;
}
static HRESULT WINAPI storage_load(IPersistStorage *self,IStorage *storage) {
    if(!storage)return E_POINTER;
    Package *package=OWNER(self,persist);
    if(package->storage)return CO_E_ALREADYINITIALIZED;
    if(package->standalone){
        CLSID stored;
        HRESULT hr=ReadClassStg(storage,&stored);
        if(FAILED(hr))return hr;
        if(package->picture_object && !IsEqualCLSID(&stored,&package->class_id))return STG_E_INVALIDHEADER;
        hr=load_presentations(package,storage,static_picture_format(&stored));
        if(FAILED(hr))return hr;
        package->class_id=stored;
        init_static_presentation(package);
        set_storage(package,storage);
        notify_payload(package);
        return S_OK;
    }
    IStream *stream=NULL;
    HRESULT hr=IStorage_OpenStream(storage,native_stream,NULL,STGM_READ|STGM_SHARE_EXCLUSIVE,0,&stream);
    if(FAILED(hr))return hr;
    BYTE header[4];ULONG bytes=0;
    hr=IStream_Read(stream,header,sizeof header,&bytes);
    BYTE *data=NULL;DWORD size=0;
    if(SUCCEEDED(hr)){
        if(bytes!=sizeof header || get32(header)>native_limit-sizeof header)hr=STG_E_INVALIDHEADER;
        else{
            size=get32(header)+sizeof header;
            data=allocate(size);
            if(!data)hr=E_OUTOFMEMORY;
            else{
                memcpy(data,header,sizeof header);
                hr=IStream_Read(stream,data+sizeof header,size-sizeof header,&bytes);
                if(SUCCEEDED(hr) && (bytes!=size-sizeof header || !parse_native(data,size,NULL,NULL)))hr=STG_E_INVALIDHEADER;
            }
        }
    }
    IStream_Release(stream);
    if(FAILED(hr)){deallocate(data);return hr;}
    hr=load_presentations(package,storage,0);
    if(FAILED(hr)){deallocate(data);return hr;}
    set_storage(package,storage);
    deallocate(package->native);deallocate(package->filename);package->filename=NULL;
    package->native=data;package->size=size;package->dirty=FALSE;
    notify_payload(package);
    return S_OK;
}
static HRESULT WINAPI storage_save(IPersistStorage *self,IStorage *storage,BOOL same) {
    Package *package=OWNER(self,persist);
    if(!storage && same)storage=package->storage;
    if(!storage)return E_POINTER;
    if(!package->standalone && !package->native)return OLE_E_BLANK;
    HRESULT hr=refresh_cache_for_save(package);
    if(FAILED(hr))return hr;
    if(package->standalone){
        hr=WriteClassStg(storage,&package->class_id);
        const CLIPFORMAT format=static_presentation(package);
        if(SUCCEEDED(hr) && package->picture_object)hr=WriteFmtUserTypeStg(storage,format,(LPOLESTR)static_picture_type(format));
        return SUCCEEDED(hr)?save_presentations(package,storage):hr;
    }
    IStream *stream=NULL;
    hr=IStorage_CreateStream(storage,native_stream,STGM_CREATE|STGM_WRITE|STGM_SHARE_EXCLUSIVE,0,0,&stream);
    if(FAILED(hr))return hr;
    ULONG copied=0;
    hr=IStream_Write(stream,package->native,package->size,&copied);
    IStream_Release(stream);
    if(SUCCEEDED(hr) && copied!=package->size)hr=STG_E_MEDIUMFULL;
    if(SUCCEEDED(hr))hr=WriteFmtUserTypeStg(storage,0,(LPOLESTR)package_type);
    if(SUCCEEDED(hr))hr=save_presentations(package,storage);
    return hr;
}
static HRESULT WINAPI storage_saved(IPersistStorage *self,IStorage *storage) {
    Package *package=OWNER(self,persist);
    if(storage)set_storage(package,storage);
    package->dirty=FALSE;package->cache_dirty=FALSE;
    return S_OK;
}
static HRESULT WINAPI storage_detach(IPersistStorage *self) {
    Package *package=OWNER(self,persist);
    const HRESULT hr=ensure_presentations(package);
    if(FAILED(hr))return hr;
    set_storage(package,NULL);
    return S_OK;
}

#include "guest_packager_picture.inc"
#include "guest_packager_contents.inc"
#include "guest_packager_presentation.inc"
#include "guest_packager_cache.inc"
#include "guest_packager_cache_control.inc"
#include "guest_packager_activation.inc"

static HRESULT WINAPI object_set_site(IOleObject *self,IOleClientSite *site) {
    Package *package=OWNER(self,object);
    if(site)IOleClientSite_AddRef(site);
    IOleClientSite *old=package->site;package->site=site;
    if(old)IOleClientSite_Release(old);
    return S_OK;
}
static HRESULT WINAPI object_site(IOleObject *self,IOleClientSite **out) {
    if(!out)return E_POINTER;
    *out=OWNER(self,object)->site;
    if(*out)IOleClientSite_AddRef(*out);
    return S_OK;
}
static HRESULT WINAPI object_names(IOleObject *self,LPCOLESTR app,LPCOLESTR object) {(void)self;(void)app;(void)object;return S_OK;}
static HRESULT WINAPI object_close(IOleObject *self,DWORD mode) {
    Package *package=OWNER(self,object);
    if(mode>OLECLOSE_PROMPTSAVE)return E_INVALIDARG;
    if((package->dirty || package->cache_dirty) && package->site && mode!=OLECLOSE_NOSAVE){
        const HRESULT hr=IOleClientSite_SaveObject(package->site);
        if(FAILED(hr))return hr;
    }
    if(mode==OLECLOSE_NOSAVE)disconnect_running_cache(package);
    else{
        const HRESULT hr=cache_on_stop(&package->cache_control);
        if(FAILED(hr))return hr;
    }
    close_package_files(package);
    return package->advises?IOleAdviseHolder_SendOnClose(package->advises):S_OK;
}
static HRESULT WINAPI object_set_moniker(IOleObject *self,DWORD which,IMoniker *moniker) {
    if(which<OLEWHICHMK_CONTAINER || which>OLEWHICHMK_OBJFULL)return E_INVALIDARG;
    Package *package=OWNER(self,object);
    IMoniker **slot=&package->monikers[which-OLEWHICHMK_CONTAINER];
    if(moniker)IMoniker_AddRef(moniker);
    IMoniker *old=*slot;*slot=moniker;
    if(old)IMoniker_Release(old);
    return package->advises?IOleAdviseHolder_SendOnRename(package->advises,moniker):S_OK;
}
static HRESULT WINAPI object_moniker(IOleObject *self,DWORD assign,DWORD which,IMoniker **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(which<OLEWHICHMK_CONTAINER || which>OLEWHICHMK_OBJFULL)return E_INVALIDARG;
    Package *package=OWNER(self,object);
    *out=package->monikers[which-OLEWHICHMK_CONTAINER];
    if(*out){IMoniker_AddRef(*out);return S_OK;}
    return package->site?IOleClientSite_GetMoniker(package->site,assign,which,out):E_FAIL;
}
static HRESULT WINAPI object_init_data(IOleObject *self,IDataObject *data,BOOL create,DWORD reserved) {
    (void)self;(void)data;(void)create;(void)reserved;return E_NOTIMPL;
}
static HRESULT WINAPI object_clipboard(IOleObject *self,DWORD reserved,IDataObject **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(reserved)return E_INVALIDARG;
    Package *package=OWNER(self,object);
    if(package->picture_object){
        SIZEL extent;
        const HRESULT hr=picture_extent(package,DVASPECT_CONTENT,&extent);
        if(FAILED(hr))return hr;
    }else if(!package->native)return OLE_E_BLANK;
    retain(package);*out=&package->data;
    return S_OK;
}
static HRESULT WINAPI object_verb(IOleObject *self,LONG verb,LPMSG msg,IOleClientSite *site,LONG index,HWND parent,LPCRECT rect) {
    (void)msg;(void)site;(void)rect;
    Package *package=OWNER(self,object);
    if(package->picture_object)return OLEOBJ_E_INVALIDVERB;
    if(index!=0 && index!=-1)return DV_E_LINDEX;
    if(verb<0 && verb!=OLEIVERB_SHOW && verb!=OLEIVERB_OPEN)return E_NOTIMPL;
    const HRESULT hr=activate_package(package,parent);
    return SUCCEEDED(hr) && verb>OLEIVERB_PRIMARY?OLEOBJ_S_INVALIDVERB:hr;
}
static HRESULT WINAPI object_verbs(IOleObject *self,IEnumOLEVERB **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    return OWNER(self,object)->picture_object?OLEOBJ_E_NOVERBS:OleRegEnumVerbs(&package_class,out);
}
static HRESULT WINAPI object_update(IOleObject *self) {
    Package *package=OWNER(self,object);
    if(package->picture_object){
        SIZEL extent;
        return picture_extent(package,DVASPECT_CONTENT,&extent);
    }
    return package->native?S_OK:OLE_E_BLANK;
}
static HRESULT WINAPI object_class(IOleObject *self,CLSID *out) {return get_class(OWNER(self,object),out);}
static HRESULT WINAPI object_type(IOleObject *self,DWORD kind,LPOLESTR *out) {
    if(kind<USERCLASSTYPE_FULL || kind>USERCLASSTYPE_APPNAME)return E_INVALIDARG;
    const Package *package=OWNER(self,object);
    return task_text(package->picture_object?static_picture_type(static_presentation(package)):package_type,out);
}
static HRESULT WINAPI object_set_extent(IOleObject *self,DWORD aspect,SIZEL *size) {
    (void)self;(void)size;return image_aspect(aspect)?E_NOTIMPL:DV_E_DVASPECT;
}
static HRESULT WINAPI object_extent(IOleObject *self,DWORD aspect,SIZEL *size) {
    return picture_extent(OWNER(self,object),aspect,size);
}
static HRESULT WINAPI object_advise(IOleObject *self,IAdviseSink *sink,DWORD *connection) {
    Package *package=OWNER(self,object);
    if(!sink || !connection)return E_POINTER;
    *connection=0;
    if(!package->advises){
        const HRESULT hr=CreateOleAdviseHolder(&package->advises);
        if(FAILED(hr))return hr;
    }
    return IOleAdviseHolder_Advise(package->advises,sink,connection);
}
static HRESULT WINAPI object_unadvise(IOleObject *self,DWORD connection) {
    IOleAdviseHolder *holder=OWNER(self,object)->advises;
    return holder?IOleAdviseHolder_Unadvise(holder,connection):OLE_E_NOCONNECTION;
}
static HRESULT WINAPI object_enum_advise(IOleObject *self,IEnumSTATDATA **out) {
    if(!out)return E_POINTER;
    *out=NULL;Package *package=OWNER(self,object);
    if(!package->advises){
        const HRESULT hr=CreateOleAdviseHolder(&package->advises);
        if(FAILED(hr))return hr;
    }
    return IOleAdviseHolder_EnumAdvise(package->advises,out);
}
static HRESULT WINAPI object_misc(IOleObject *self,DWORD aspect,DWORD *out) {
    if(!out)return E_POINTER;
    *out=0;
    if(!image_aspect(aspect))return DV_E_DVASPECT;
    if(OWNER(self,object)->picture_object)*out=OLEMISC_STATIC|OLEMISC_CANTLINKINSIDE;
    return S_OK;
}
static HRESULT WINAPI object_colors(IOleObject *self,LOGPALETTE *palette) {(void)self;(void)palette;return E_NOTIMPL;}

static IPersistFileVtbl file_methods={file_query,file_retain,file_release,file_class,file_dirty,file_load,file_save,file_saved,file_current};
static IPersistStorageVtbl storage_methods={storage_query,storage_retain,storage_release,storage_class,storage_dirty,
    storage_init,storage_load,storage_save,storage_saved,storage_detach};
static IOleObjectVtbl object_methods={object_query,object_retain,object_release,object_set_site,object_site,object_names,
    object_close,object_set_moniker,object_moniker,object_init_data,object_clipboard,object_verb,object_verbs,
    object_update,object_update,object_class,object_type,object_set_extent,object_extent,object_advise,
    object_unadvise,object_enum_advise,object_misc,object_colors};

static ULONG WINAPI factory_retain(IClassFactory *self) {(void)self;return (ULONG)InterlockedIncrement(&factory_refs);}
static ULONG WINAPI factory_release(IClassFactory *self) {(void)self;return (ULONG)InterlockedDecrement(&factory_refs);}
static HRESULT WINAPI factory_query(IClassFactory *self,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if(!IsEqualIID(iid,&IID_IUnknown) && !IsEqualIID(iid,&IID_IClassFactory))return E_NOINTERFACE;
    factory_retain(self);*out=self;
    return S_OK;
}
typedef enum PackageKind {FILE_PACKAGE,DATA_CACHE,STATIC_PICTURE} PackageKind;
static HRESULT create_package(IUnknown *outer,REFCLSID clsid,REFIID iid,void **out,PackageKind kind) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!clsid || !iid)return E_INVALIDARG;
    if(outer && (kind!=DATA_CACHE || !IsEqualIID(iid,&IID_IUnknown)))return CLASS_E_NOAGGREGATION;
    Package *package=allocate(sizeof(*package));
    if(!package)return E_OUTOFMEMORY;
    package->inner.lpVtbl=&inner_methods;
    package->outer=outer;
    package->standalone=kind!=FILE_PACKAGE;
    package->picture_object=kind==STATIC_PICTURE;
    package->class_id=*clsid;
    package->object.lpVtbl=&object_methods;package->file.lpVtbl=&file_methods;package->persist.lpVtbl=&storage_methods;
    package->data.lpVtbl=&data_methods;package->view.lpVtbl=&view_methods;
    package->cache.lpVtbl=&cache_methods;
    package->cache_control.lpVtbl=&cache_control_methods;
    if(package->standalone)init_static_presentation(package);
    package->refs=1;InterlockedIncrement(&objects);
    const HRESULT hr=query(package,iid,out);release(package);
    return hr;
}
static HRESULT WINAPI factory_create(IClassFactory *self,IUnknown *outer,REFIID iid,void **out) {
    (void)self;
    return create_package(outer,&package_class,iid,out,FILE_PACKAGE);
}
static HRESULT WINAPI factory_lock(IClassFactory *self,BOOL lock) {
    (void)self;
    if(lock)InterlockedIncrement(&server_locks);
    else{
        LONG observed=InterlockedCompareExchange(&server_locks,0,0);
        while(observed){
            const LONG previous=InterlockedCompareExchange(&server_locks,observed-1,observed);
            if(previous==observed)break;
            observed=previous;
        }
    }
    return S_OK;
}
static IClassFactoryVtbl factory_methods={factory_query,factory_retain,factory_release,factory_create,factory_lock};
static IClassFactory factory={&factory_methods};

typedef struct PictureFactory {
    IClassFactory iface;
    const CLSID *class_id;
} PictureFactory;
static HRESULT WINAPI picture_factory_create(IClassFactory *self,IUnknown *outer,REFIID iid,void **out) {
    return create_package(outer,((PictureFactory *)self)->class_id,iid,out,STATIC_PICTURE);
}
static IClassFactoryVtbl picture_factory_methods={factory_query,factory_retain,factory_release,picture_factory_create,factory_lock};
static PictureFactory picture_factories[]={
    {{&picture_factory_methods},&CLSID_Picture_Metafile},
    {{&picture_factory_methods},&CLSID_Picture_Dib},
    {{&picture_factory_methods},&CLSID_Picture_EnhMetafile}
};

#include "guest_ole_default_handler.inc"

typedef struct CacheFactory CacheFactory;
typedef struct CacheFactoryVtbl {
    HRESULT (WINAPI *QueryInterface)(CacheFactory *,REFIID,void **);
    ULONG (WINAPI *AddRef)(CacheFactory *);
    ULONG (WINAPI *Release)(CacheFactory *);
    HRESULT (WINAPI *CreateCache)(CacheFactory *,IUnknown *,REFCLSID,REFIID,void **);
    HRESULT (WINAPI *CreateHandler)(CacheFactory *,IUnknown *,REFCLSID,DWORD,IClassFactory *,REFIID,void **);
} CacheFactoryVtbl;
struct CacheFactory {const CacheFactoryVtbl *lpVtbl;};
static ULONG WINAPI cache_factory_retain(CacheFactory *self) {(void)self;return (ULONG)InterlockedIncrement(&factory_refs);}
static ULONG WINAPI cache_factory_release(CacheFactory *self) {(void)self;return (ULONG)InterlockedDecrement(&factory_refs);}
static HRESULT WINAPI cache_factory_query(CacheFactory *self,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if(!IsEqualIID(iid,&IID_IUnknown) && memcmp(iid,cache_factory_guid,sizeof cache_factory_guid))return E_NOINTERFACE;
    *out=self;
    cache_factory_retain(self);
    return S_OK;
}
static HRESULT WINAPI cache_factory_create(CacheFactory *self,IUnknown *outer,REFCLSID clsid,REFIID iid,void **out) {
    (void)self;
    return create_package(outer,clsid,iid,out,DATA_CACHE);
}
static HRESULT WINAPI cache_factory_handler(CacheFactory *self,IUnknown *outer,REFCLSID clsid,DWORD flags,
                                            IClassFactory *factory,REFIID iid,void **out) {
    (void)self;
    return handler_create(outer,clsid,flags,factory,iid,out);
}
static const CacheFactoryVtbl cache_factory_methods={
    cache_factory_query,cache_factory_retain,cache_factory_release,cache_factory_create,cache_factory_handler
};
static CacheFactory cache_factory={&cache_factory_methods};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!clsid || !iid)return E_INVALIDARG;
    if(!memcmp(clsid,cache_factory_guid,sizeof cache_factory_guid))return cache_factory_query(&cache_factory,iid,out);
    if(IsEqualCLSID(clsid,&ole_link_class))return factory_query(&link_factory,iid,out);
    for(unsigned i=0;i<sizeof picture_factories/sizeof picture_factories[0];++i)
        if(IsEqualCLSID(clsid,picture_factories[i].class_id))return factory_query(&picture_factories[i].iface,iid,out);
    if(!IsEqualCLSID(clsid,&package_class))return CLASS_E_CLASSNOTAVAILABLE;
    return factory_query(&factory,iid,out);
}
HRESULT WINAPI DllCanUnloadNow(void) {
    return InterlockedCompareExchange(&objects,0,0) || InterlockedCompareExchange(&factory_refs,0,0) ||
           InterlockedCompareExchange(&server_locks,0,0)?S_FALSE:S_OK;
}
static const WCHAR class_key[]=L"CLSID\\{0003000C-0000-0000-C000-000000000046}";
static LSTATUS set_string(const WCHAR *key,const WCHAR *name,const WCHAR *value) {
    return RegSetKeyValueW(HKEY_CLASSES_ROOT,key,name,REG_SZ,value,((DWORD)lstrlenW(value)+1)*sizeof(WCHAR));
}
HRESULT WINAPI DllRegisterServer(void) {
    LSTATUS status=set_string(class_key,NULL,package_type);
    const WCHAR server_key[]=L"CLSID\\{0003000C-0000-0000-C000-000000000046}\\InprocServer32";
    if(!status)status=set_string(server_key,NULL,L"C:\\Windows\\System32\\packager.dll");
    if(!status)status=set_string(server_key,L"ThreadingModel",L"Apartment");
    if(!status)status=set_string(L"Package",NULL,package_type);
    if(!status)status=set_string(L"Package\\CLSID",NULL,L"{0003000C-0000-0000-C000-000000000046}");
    return HRESULT_FROM_WIN32(status);
}
HRESULT WINAPI DllUnregisterServer(void) {
    LSTATUS result=RegDeleteTreeW(HKEY_CLASSES_ROOT,class_key);
    if(result==ERROR_FILE_NOT_FOUND || result==ERROR_PATH_NOT_FOUND)result=ERROR_SUCCESS;
    const LSTATUS progid=RegDeleteTreeW(HKEY_CLASSES_ROOT,L"Package");
    if(!result && progid!=ERROR_FILE_NOT_FOUND && progid!=ERROR_PATH_NOT_FOUND)result=progid;
    return HRESULT_FROM_WIN32(result);
}
