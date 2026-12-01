#include <shlwapi.h>

/* MAPI 配置介面物件。IStream 的檔案存取、共用、複製游標及最後關閉語義由 Shell 檔案串流承接。 */
typedef struct {
    IStream iface;
    LONG references;
    LPALLOCATEBUFFER allocate;
    LPFREEBUFFER release;
    IStream *file;
} MapiFileStream;
static IStreamVtbl mapi_file_vtable;

static HRESULT make_mapi_stream(LPALLOCATEBUFFER allocate,LPFREEBUFFER release,MapiFileStream **out){
    void *p=NULL;
    HRESULT hr=allocate(sizeof(MapiFileStream),&p);
    if(FAILED(hr))return hr;
    if(!p)return E_OUTOFMEMORY;
    MapiFileStream *s=p;
    *s=(MapiFileStream){.iface={&mapi_file_vtable},.references=1,.allocate=allocate,.release=release};
    *out=s;
    return S_OK;
}
static ULONG WINAPI mapi_file_addref(IStream *self){
    return InterlockedIncrement(&((MapiFileStream *)self)->references);
}
static ULONG WINAPI mapi_file_release(IStream *self){
    MapiFileStream *s=(MapiFileStream *)self;
    ULONG count=InterlockedDecrement(&s->references);
    if(!count){
        if(s->file)s->file->lpVtbl->Release(s->file);
        s->release(s);
    }
    return count;
}
static HRESULT WINAPI mapi_file_query(IStream *self,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_POINTER;
    IStream *file=((MapiFileStream *)self)->file;
    IUnknown *found=NULL;
    HRESULT hr=file->lpVtbl->QueryInterface(file,iid,(void **)&found);
    if(FAILED(hr))return hr;
    found->lpVtbl->Release(found);
    mapi_file_addref(self);
    *out=self;
    return S_OK;
}
static HRESULT WINAPI mapi_file_read(IStream *self,void *data,ULONG n,ULONG *got){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->Read(f,data,n,got);
}
static HRESULT WINAPI mapi_file_write(IStream *self,const void *data,ULONG n,ULONG *put){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->Write(f,data,n,put);
}
static HRESULT WINAPI mapi_file_seek(IStream *self,LARGE_INTEGER off,DWORD origin,ULARGE_INTEGER *result){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->Seek(f,off,origin,result);
}
static HRESULT WINAPI mapi_file_resize(IStream *self,ULARGE_INTEGER n){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->SetSize(f,n);
}
static HRESULT WINAPI mapi_file_copy(IStream *self,IStream *dest,ULARGE_INTEGER n,ULARGE_INTEGER *got,ULARGE_INTEGER *put){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->CopyTo(f,dest,n,got,put);
}
static HRESULT WINAPI mapi_file_commit(IStream *self,DWORD flags){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->Commit(f,flags);
}
static HRESULT WINAPI mapi_file_revert(IStream *self){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->Revert(f);
}
static HRESULT WINAPI mapi_file_lock(IStream *self,ULARGE_INTEGER off,ULARGE_INTEGER n,DWORD kind){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->LockRegion(f,off,n,kind);
}
static HRESULT WINAPI mapi_file_unlock(IStream *self,ULARGE_INTEGER off,ULARGE_INTEGER n,DWORD kind){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->UnlockRegion(f,off,n,kind);
}
static HRESULT WINAPI mapi_file_stat(IStream *self,STATSTG *stat,DWORD flags){
    IStream *f=((MapiFileStream *)self)->file;return f->lpVtbl->Stat(f,stat,flags);
}
static HRESULT WINAPI mapi_file_clone(IStream *self,IStream **out){
    if(!out)return E_POINTER;
    *out=NULL;
    MapiFileStream *s=(MapiFileStream *)self,*copy=NULL;
    HRESULT hr=make_mapi_stream(s->allocate,s->release,&copy);
    if(FAILED(hr))return hr;
    hr=s->file->lpVtbl->Clone(s->file,&copy->file);
    if(FAILED(hr)){mapi_file_release(&copy->iface);return hr;}
    *out=&copy->iface;
    return S_OK;
}
static IStreamVtbl mapi_file_vtable={
    mapi_file_query,mapi_file_addref,mapi_file_release,mapi_file_read,mapi_file_write,mapi_file_seek,
    mapi_file_resize,mapi_file_copy,mapi_file_commit,mapi_file_revert,mapi_file_lock,mapi_file_unlock,mapi_file_stat,mapi_file_clone
};

static HRESULT mapi_file_error(HRESULT hr){
    if(hr==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr==HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND) ||
       hr==STG_E_FILENOTFOUND || hr==STG_E_PATHNOTFOUND)return MAPI_E_NOT_FOUND;
    if(hr==STG_E_ACCESSDENIED)return MAPI_E_NO_ACCESS;
    return hr;
}
static HRESULT mapi_temp_stream(MapiFileStream *stream,DWORD mode,const char *directory,const char *prefix){
    WCHAR stem[4]=L"SOF";
    if(prefix && !MultiByteToWideChar(CP_ACP,0,prefix,-1,stem,4))return E_INVALIDARG;
    unsigned stem_length=0;
    while(stem[stem_length]){
        WCHAR ch=stem[stem_length++];
        if(ch<32 || ch==L'\\' || ch==L'/' || ch==L':' || ch==L'*' || ch==L'?' ||
           ch==L'"' || ch==L'<' || ch==L'>' || ch==L'|')return E_INVALIDARG;
    }
    DWORD capacity=directory?(DWORD)MultiByteToWideChar(CP_ACP,0,directory,-1,NULL,0):GetTempPathW(0,NULL);
    BOOL current=!directory && !capacity;
    if(current)capacity=GetCurrentDirectoryW(0,NULL);
    if(!capacity || capacity>32767)return E_INVALIDARG;
    WCHAR *path=NULL;
    HRESULT hr=stream->allocate((capacity+14)*sizeof(*path),(void **)&path);
    if(FAILED(hr))return hr;
    if(!path)return E_OUTOFMEMORY;
    DWORD length;
    if(directory){
        int n=MultiByteToWideChar(CP_ACP,0,directory,-1,path,(int)capacity);
        length=n?(DWORD)n-1:0;
    }else length=current?GetCurrentDirectoryW(capacity,path):GetTempPathW(capacity,path);
    if(!length || length>=capacity){stream->release(path);return MAPI_E_NOT_FOUND;}
    if(path[length-1]!=L'\\' && path[length-1]!=L'/')path[length++]=L'\\';
    for(unsigned i=0;i<stem_length;++i)path[length++]=stem[i];
    static const WCHAR hex[]=L"0123456789ABCDEF";
    static LONG next;
    for(unsigned i=0;i<5;++i)path[length+4+i]=L".TMP"[i];
    for(unsigned i=0;i<65536;++i){
        unsigned serial=(unsigned)InterlockedIncrement(&next);
        for(unsigned j=0;j<4;++j)path[length+j]=hex[(serial>>(12-4*j))&15];
        /* fCreate 且未帶 STGM_CREATE 會以 CREATE_NEW 原子取得檔名。 */
        hr=SHCreateStreamOnFileEx(path,mode&~STGM_CREATE,FILE_ATTRIBUTE_TEMPORARY,TRUE,NULL,&stream->file);
        if(hr!=HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) && hr!=HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) &&
           hr!=HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) && hr!=STG_E_FILEALREADYEXISTS && hr!=STG_E_SHAREVIOLATION)break;
    }
    stream->release(path);
    return mapi_file_error(hr);
}
HRESULT WINAPI OpenStreamOnFile(LPALLOCATEBUFFER allocate,LPFREEBUFFER release,ULONG flags,char *name,char *prefix,IStream **out){
    const ULONG unique=0x80000000U;
    if(!out)return E_INVALIDARG;
    *out=NULL;
    if(!allocate || !release || ((flags&STGM_CREATE) && (flags&3)!=STGM_READWRITE) ||
       ((flags&unique) && !(flags&STGM_CREATE)) ||
       (!name && (flags&(STGM_CREATE|STGM_DELETEONRELEASE))!=(STGM_CREATE|STGM_DELETEONRELEASE)))
        return E_INVALIDARG;
    MapiFileStream *s=NULL;
    HRESULT hr=make_mapi_stream(allocate,release,&s);
    if(FAILED(hr))return hr;
    if(!name || (flags&unique))hr=mapi_temp_stream(s,flags&~unique,name,prefix);
    else hr=mapi_file_error(SHCreateStreamOnFileA(name,flags,&s->file));
    if(FAILED(hr)){mapi_file_release(&s->iface);return hr;}
    *out=&s->iface;
    return S_OK;
}
