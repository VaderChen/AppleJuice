#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objidl.h>
#include "guest_shell_link_format.h"

// 屬性、生命週期與位元組解析在客體執行。檔案、PIDL 與碼頁沿用引擎既有服務。
typedef struct ShellLink {
    IShellLinkW wide;
    IShellLinkA ansi;
    IPersistFile file;
    IPersistStream stream;
    IShellLinkDataList list;
    LONG refs;
    SRWLOCK lock;
    BOOL dirty;
    ULONGLONG revision;
    WCHAR *file_name;
    LinkData data;
} ShellLink;

static const IShellLinkWVtbl wide_vtable;
static const IShellLinkAVtbl ansi_vtable;
static const IPersistFileVtbl file_vtable;
static const IPersistStreamVtbl stream_vtable;
static const IShellLinkDataListVtbl list_vtable;
static LONG objects, server_locks;

#define LINK_OWNER(view, name) CONTAINING_RECORD(view, ShellLink, name)

static ULONG retain(ShellLink *link) {
    return (ULONG)InterlockedIncrement(&link->refs);
}

static ULONG release(ShellLink *link) {
    const ULONG refs=(ULONG)InterlockedDecrement(&link->refs);
    if (!refs) {
        link_destroy(&link->data);
        link_free(link->file_name);
        link_free(link);
        InterlockedDecrement(&objects);
    }
    return refs;
}

static HRESULT query(ShellLink *link, REFIID iid, void **out) {
    if (!out)
        return E_POINTER;
    *out=NULL;
    if (!iid)
        return E_INVALIDARG;
    if (IsEqualIID(iid,&IID_IUnknown) || IsEqualIID(iid,&IID_IShellLinkW))
        *out=&link->wide;
    else if (IsEqualIID(iid,&IID_IShellLinkA))
        *out=&link->ansi;
    else if (IsEqualIID(iid,&IID_IPersist) || IsEqualIID(iid,&IID_IPersistFile))
        *out=&link->file;
    else if (IsEqualIID(iid,&IID_IPersistStream))
        *out=&link->stream;
    else if (IsEqualIID(iid,&IID_IShellLinkDataList))
        *out=&link->list;
    else
        return E_NOINTERFACE;
    retain(link);
    return S_OK;
}

#define LINK_IUNKNOWN(type, field) \
    static HRESULT WINAPI field##_query(type *self, REFIID iid, void **out) { return query(LINK_OWNER(self,field),iid,out); } \
    static ULONG WINAPI field##_retain(type *self) { return retain(LINK_OWNER(self,field)); } \
    static ULONG WINAPI field##_release(type *self) { return release(LINK_OWNER(self,field)); }
LINK_IUNKNOWN(IShellLinkW,wide)
LINK_IUNKNOWN(IShellLinkA,ansi)
LINK_IUNKNOWN(IPersistFile,file)
LINK_IUNKNOWN(IPersistStream,stream)
LINK_IUNKNOWN(IShellLinkDataList,list)

static void mark_dirty(ShellLink *link) {
    link->dirty=TRUE;
    ++link->revision;
}

static HRESULT copy_wide(LPWSTR output, int capacity, const WCHAR *text) {
    if (!output)
        return E_POINTER;
    if (capacity<=0)
        return E_INVALIDARG;
    DWORD count=link_text_length(text);
    if (count>=(DWORD)capacity) {
        count=(DWORD)capacity-1;
        if (count && text[count-1]>=0xd800 && text[count-1]<=0xdbff)
            --count;
    }
    if (count)
        memcpy(output,text,count*sizeof(WCHAR));
    output[count]=0;
    return S_OK;
}

static HRESULT copy_ansi(LPSTR output, int capacity, const WCHAR *text) {
    if (!output)
        return E_POINTER;
    if (capacity<=0)
        return E_INVALIDARG;
    output[0]=0;
    const WCHAR *wide=link_text(text);
    int length=(int)link_text_length(wide);
    if (!length)
        return S_OK;
    // 以整個 Unicode 字元為單位縮小來源，避免留下半個 DBCS 或 UTF-8 字元。
    int low=0,high=length;
    while (low<high) {
        const int mid=low+(high-low+1)/2;
        const int bytes=WideCharToMultiByte(CP_ACP,0,wide,mid,NULL,0,NULL,NULL);
        if (bytes>0 && bytes<capacity)
            low=mid;
        else
            high=mid-1;
    }
    length=low;
    if (length && wide[length-1]>=0xd800 && wide[length-1]<=0xdbff)
        --length;
    if (length) {
        const int copied=WideCharToMultiByte(CP_ACP,0,wide,length,output,capacity-1,NULL,NULL);
        if (!copied)
            return HRESULT_FROM_WIN32(GetLastError());
        output[copied]=0;
    }
    return S_OK;
}

static HRESULT absolute_path(const WCHAR *input, WCHAR **output) {
    if (!input || !*input)
        return E_INVALIDARG;
    const DWORD capacity=GetFullPathNameW(input,0,NULL,NULL);
    if (!capacity)
        return HRESULT_FROM_WIN32(GetLastError());
    if (capacity>LINK_MAX_TEXT+1)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    WCHAR *path=link_alloc(capacity*sizeof(WCHAR));
    if (!path)
        return E_OUTOFMEMORY;
    const DWORD copied=GetFullPathNameW(input,capacity,path,NULL);
    if (!copied || copied>=capacity) {
        const HRESULT hr=HRESULT_FROM_WIN32(copied?ERROR_INSUFFICIENT_BUFFER:GetLastError());
        link_free(path);
        return hr;
    }
    *output=path;
    return S_OK;
}

static HRESULT relative_candidate(const WCHAR *path, const WCHAR *link_file, WCHAR **out) {
    if (*path==L'\\' || *path==L'/' || (path[0] && path[1]==L':') || !link_file)
        return absolute_path(path,out);
    WCHAR *base=NULL,*joined=NULL;
    HRESULT hr=link_copy_text(&base,link_file);
    if (SUCCEEDED(hr) && base) {
        DWORD parent=link_text_length(base);
        while (parent && base[parent-1]!=L'\\' && base[parent-1]!=L'/')
            --parent;
        base[parent]=0;
        hr=link_join_path(&joined,base,path);
        if (SUCCEEDED(hr))
            hr=absolute_path(joined,out);
    }
    link_free(base);
    link_free(joined);
    return hr;
}

static HRESULT best_path(ShellLink *link, DWORD flags, WCHAR **out) {
    LinkData *data=&link->data;
    const WCHAR *relative=data->strings[RelativePath];
    if ((flags&SLGP_RELATIVEPRIORITY) && link->file_name && relative && *relative) {
        const HRESULT hr=relative_candidate(relative,link->file_name,out);
        if (hr==S_OK && GetFileAttributesW(*out)!=INVALID_FILE_ATTRIBUTES)
            return hr;
        link_free(*out);
        *out=NULL;
    }
    if (data->target && *data->target) {
        if (flags&SLGP_RAWPATH)
            return link_copy_text(out,data->target);
        if (link_u32(data->header+20)&LINK_ENVIRONMENT)
            return link_expand_path(data->target,out);
        return link_copy_text(out,data->target);
    }
    if (data->idlist.size) {
        WCHAR path[MAX_PATH];
        if (SHGetPathFromIDListW((const ITEMIDLIST *)data->idlist.bytes,path))
            return link_copy_text(out,path);
    }
    if (relative && *relative)
        return flags&SLGP_RAWPATH?link_copy_text(out,relative):relative_candidate(relative,link->file_name,out);
    return S_FALSE;
}

static HRESULT get_path(ShellLink *link, void *out, int capacity, void *data, DWORD flags, BOOL unicode) {
    if (!out)
        return E_POINTER;
    if (capacity<=0)
        return E_INVALIDARG;
    if (unicode) ((WCHAR *)out)[0]=0;
    else ((char *)out)[0]=0;
    if (data)
        memset(data,0,unicode?sizeof(WIN32_FIND_DATAW):sizeof(WIN32_FIND_DATAA));
    WCHAR *path=NULL,*short_path=NULL;
    AcquireSRWLockShared(&link->lock);
    HRESULT hr=best_path(link,flags,&path);
    ReleaseSRWLockShared(&link->lock);
    if (hr==S_OK && path && *path) {
        const WCHAR *display=path;
        if (flags&SLGP_SHORTPATH) {
            const DWORD count=GetShortPathNameW(path,NULL,0);
            if (count && count<=LINK_MAX_TEXT+1) {
                short_path=link_alloc(count*sizeof(WCHAR));
                if (short_path) {
                    const DWORD copied=GetShortPathNameW(path,short_path,count);
                    if (copied && copied<count) display=short_path;
                }
            }
        }
        hr=unicode ? copy_wide(out,capacity,display) : copy_ansi(out,capacity,display);
        if (data && SUCCEEDED(hr)) {
            HANDLE search=INVALID_HANDLE_VALUE;
            if (unicode) search=FindFirstFileW(path,data);
            else {
                const int count=WideCharToMultiByte(CP_ACP,0,path,-1,NULL,0,NULL,NULL);
                char *encoded=count>0?link_alloc((SIZE_T)count):NULL;
                if (encoded && WideCharToMultiByte(CP_ACP,0,path,-1,encoded,count,NULL,NULL))
                    search=FindFirstFileA(encoded,data);
                link_free(encoded);
            }
            if (search!=INVALID_HANDLE_VALUE)
                FindClose(search);
        }
    } else if (hr==S_OK) {
        hr=S_FALSE;
    }
    link_free(path);
    link_free(short_path);
    return hr;
}

static HRESULT WINAPI wide_get_path(IShellLinkW *s, LPWSTR p, int n, WIN32_FIND_DATAW *f, DWORD flags) {
    return get_path(LINK_OWNER(s,wide),p,n,f,flags,TRUE);
}
static HRESULT WINAPI ansi_get_path(IShellLinkA *s, LPSTR p, int n, WIN32_FIND_DATAA *f, DWORD flags) {
    return get_path(LINK_OWNER(s,ansi),p,n,f,flags,FALSE);
}

static HRESULT set_path(ShellLink *link, const WCHAR *value) {
    if (!value)
        return E_INVALIDARG;
    const DWORD length=link_text_length(value);
    if (length>LINK_MAX_TEXT)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    WCHAR *path=NULL;
    HRESULT hr=S_OK;
    BOOL environment=FALSE, opening=FALSE;
    for (DWORD at=0;at<length;++at) {
        if (value[at]!=L'%')
            continue;
        if (opening && at && value[at-1]!=L'%') {environment=TRUE;break;}
        opening=TRUE;
    }
    if (*value)
        hr=environment?link_copy_text(&path,value):absolute_path(value,&path);
    if (FAILED(hr))
        return hr;
    LinkBlock extra={0};
    if (environment) {
        if (length>=MAX_PATH)
            hr=HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
        else if (!(extra.bytes=link_alloc(788)))
            hr=E_OUTOFMEMORY;
        else {
            extra.size=788;
            link_put32(extra.bytes,extra.size);
            link_put32(extra.bytes+4,EXP_SZ_LINK_SIG);
            hr=copy_ansi((char *)extra.bytes+8,MAX_PATH,path);
            for (DWORD i=0;i<length;++i)
                link_put16(extra.bytes+268+i*2,path[i]);
        }
        if (FAILED(hr)) {
            link_free(path);
            link_free(extra.bytes);
            return hr;
        }
    }
    AcquireSRWLockExclusive(&link->lock);
    link_free(link->data.target);
    link->data.target=path;
    link_copy_block(&link->data.info,NULL,0);
    link_copy_block(&link->data.idlist,NULL,0);
    // SetPath 取代連結目標，舊追蹤資料不能繼續指向先前的檔案。
    link_free(link->data.extras.bytes);
    link->data.extras=extra;
    const DWORD flags=link_u32(link->data.header+20)&~(LINK_SKIP_INFO|LINK_ENVIRONMENT);
    link_put32(link->data.header+20,flags|(environment?LINK_ENVIRONMENT:0));
    mark_dirty(link);
    ReleaseSRWLockExclusive(&link->lock);
    return S_OK;
}

static HRESULT WINAPI wide_set_path(IShellLinkW *self,LPCWSTR value) {
    return set_path(LINK_OWNER(self,wide),value);
}
static HRESULT WINAPI ansi_set_path(IShellLinkA *self,LPCSTR value) {
    WCHAR *text=NULL;
    HRESULT hr=value?link_from_ansi(&text,value,-1):E_INVALIDARG;
    if (SUCCEEDED(hr)) hr=set_path(LINK_OWNER(self,ansi),link_text(text));
    link_free(text);
    return hr;
}

static HRESULT get_idlist(ShellLink *link, PIDLIST_ABSOLUTE *out) {
    if (!out)
        return E_POINTER;
    *out=NULL;
    AcquireSRWLockShared(&link->lock);
    HRESULT hr=S_FALSE;
    if (link->data.idlist.size) {
        *out=CoTaskMemAlloc(link->data.idlist.size);
        hr=*out?S_OK:E_OUTOFMEMORY;
        if (*out)
            memcpy(*out,link->data.idlist.bytes,link->data.idlist.size);
    } else {
        WCHAR *path=NULL;
        hr=best_path(link,0,&path);
        if (hr==S_OK && path) {
            *out=SHSimpleIDListFromPath(path);
            hr=*out?S_OK:S_FALSE;
        }
        link_free(path);
    }
    ReleaseSRWLockShared(&link->lock);
    return hr;
}

static HRESULT set_idlist(ShellLink *link, PCIDLIST_ABSOLUTE pidl) {
    LinkBlock copy={0};
    WCHAR *path=NULL;
    if (pidl) {
        const UINT size=ILGetSize(pidl);
        if (!size || size>65535 || !link_valid_idlist((const BYTE *)pidl,size))
            return E_INVALIDARG;
        HRESULT hr=link_copy_block(&copy,(const BYTE *)pidl,size);
        if (FAILED(hr))
            return hr;
        WCHAR name[MAX_PATH];
        if (SHGetPathFromIDListW(pidl,name)) {
            hr=link_copy_text(&path,name);
            if (FAILED(hr)) {
                link_free(copy.bytes);
                return hr;
            }
        }
    }
    AcquireSRWLockExclusive(&link->lock);
    link_free(link->data.idlist.bytes);
    link->data.idlist=copy;
    link_free(link->data.target);
    link->data.target=path;
    link_copy_block(&link->data.info,NULL,0);
    link_copy_block(&link->data.extras,NULL,0);
    link_put32(link->data.header+20,link_u32(link->data.header+20)&~(LINK_ENVIRONMENT|LINK_SKIP_INFO));
    mark_dirty(link);
    ReleaseSRWLockExclusive(&link->lock);
    return S_OK;
}

static HRESULT resolve_path(ShellLink *link, DWORD flags) {
    AcquireSRWLockExclusive(&link->lock);
    WCHAR *path=NULL;
    BOOL changed=FALSE;
    HRESULT hr=best_path(link,0,&path);
    if (hr==S_OK && path && GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES) {
        hr=HRESULT_FROM_WIN32(GetLastError());
        const WCHAR *relative=link->data.strings[RelativePath];
        if (relative && *relative) {
            link_free(path);
            path=NULL;
            const HRESULT relative_hr=relative_candidate(relative,link->file_name,&path);
            if (relative_hr==S_OK && path && GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES) {
                WCHAR *previous=link->data.target;
                link->data.target=path;
                path=previous;
                link_copy_block(&link->data.info,NULL,0);
                link_copy_block(&link->data.idlist,NULL,0);
                link_copy_block(&link->data.extras,NULL,0);
                link_put32(link->data.header+20,link_u32(link->data.header+20)&~LINK_ENVIRONMENT);
                mark_dirty(link);
                changed=TRUE;
                hr=S_OK;
            }
        }
    } else if (hr==S_FALSE && link->data.idlist.size) {
        // 非檔案系統的目標保留其識別清單。
        hr=S_OK;
    }
    const BOOL save=changed && link->file_name && (flags&SLR_UPDATE) && !(flags&SLR_NOUPDATE);
    link_free(path);
    ReleaseSRWLockExclusive(&link->lock);
    if (save)
        return IPersistFile_Save(&link->file,NULL,TRUE);
    return hr;
}

static HRESULT get_string(ShellLink *link, enum LinkString field, void *output, int capacity, int *icon, BOOL unicode) {
    AcquireSRWLockShared(&link->lock);
    const WCHAR *value=link->data.strings[field];
    const HRESULT hr=unicode?copy_wide(output,capacity,value):copy_ansi(output,capacity,value);
    if (SUCCEEDED(hr) && icon) *icon=(int)link_u32(link->data.header+56);
    ReleaseSRWLockShared(&link->lock);
    return hr;
}

static HRESULT set_string(ShellLink *link, enum LinkString field, const void *text, const int *icon, BOOL unicode) {
    AcquireSRWLockExclusive(&link->lock);
    WCHAR **dest=&link->data.strings[field];
    const HRESULT hr=unicode?link_copy_text(dest,text):(text?link_from_ansi(dest,text,-1):link_copy_text(dest,NULL));
    if (SUCCEEDED(hr)) {
        if (icon) link_put32(link->data.header+56,(DWORD)*icon);
        mark_dirty(link);
    }
    ReleaseSRWLockExclusive(&link->lock);
    return hr;
}

static HRESULT link_get_scalar(ShellLink *link, unsigned offset, void *output) {
    if (!output) return E_POINTER;
    AcquireSRWLockShared(&link->lock);
    if (offset==64) *(WORD *)output=(WORD)link_u16(link->data.header+offset);
    else *(int *)output=(int)link_u32(link->data.header+offset);
    ReleaseSRWLockShared(&link->lock);
    return S_OK;
}

static HRESULT link_set_scalar(ShellLink *link, unsigned offset, DWORD value) {
    AcquireSRWLockExclusive(&link->lock);
    if (offset==64) link_put16(link->data.header+offset,value);
    else link_put32(link->data.header+offset,value);
    mark_dirty(link);
    ReleaseSRWLockExclusive(&link->lock);
    return S_OK;
}

#define PROPERTY(type, prefix, input_type, output_type, unicode, name, field) \
    static HRESULT WINAPI prefix##_get_##name(type *s, output_type b, int n) { return get_string(LINK_OWNER(s,prefix),field,b,n,NULL,unicode); } \
    static HRESULT WINAPI prefix##_set_##name(type *s, input_type b) { return set_string(LINK_OWNER(s,prefix),field,b,NULL,unicode); }
#define SHELL_LINK_METHODS(type, prefix, input_type, output_type, unicode) \
    PROPERTY(type,prefix,input_type,output_type,unicode,description,Description) \
    PROPERTY(type,prefix,input_type,output_type,unicode,workdir,WorkingDirectory) \
    PROPERTY(type,prefix,input_type,output_type,unicode,arguments,Arguments) \
    static HRESULT WINAPI prefix##_get_id(type *s, PIDLIST_ABSOLUTE *out) { return get_idlist(LINK_OWNER(s,prefix),out); } \
    static HRESULT WINAPI prefix##_set_id(type *s, PCIDLIST_ABSOLUTE id) { return set_idlist(LINK_OWNER(s,prefix),id); } \
    static HRESULT WINAPI prefix##_get_hotkey(type *s, WORD *out) { return link_get_scalar(LINK_OWNER(s,prefix),64,out); } \
    static HRESULT WINAPI prefix##_set_hotkey(type *s, WORD hotkey) { return link_set_scalar(LINK_OWNER(s,prefix),64,hotkey); } \
    static HRESULT WINAPI prefix##_get_show(type *s, int *out) { return link_get_scalar(LINK_OWNER(s,prefix),60,out); } \
    static HRESULT WINAPI prefix##_set_show(type *s, int show) { return link_set_scalar(LINK_OWNER(s,prefix),60,(DWORD)show); } \
    static HRESULT WINAPI prefix##_get_icon(type *s, output_type b, int n, int *icon) { return icon?get_string(LINK_OWNER(s,prefix),IconPath,b,n,icon,unicode):E_POINTER; } \
    static HRESULT WINAPI prefix##_set_icon(type *s, input_type b, int icon) { return set_string(LINK_OWNER(s,prefix),IconPath,b,&icon,unicode); } \
    static HRESULT WINAPI prefix##_set_relative(type *s, input_type b, DWORD reserved) { return reserved?E_INVALIDARG:set_string(LINK_OWNER(s,prefix),RelativePath,b,NULL,unicode); } \
    static HRESULT WINAPI prefix##_resolve(type *s, HWND window, DWORD flags) { (void)window; return resolve_path(LINK_OWNER(s,prefix),flags); }
SHELL_LINK_METHODS(IShellLinkW,wide,LPCWSTR,LPWSTR,TRUE)
SHELL_LINK_METHODS(IShellLinkA,ansi,LPCSTR,LPSTR,FALSE)

#define LINK_VTABLE(p) \
    p##_query,p##_retain,p##_release,p##_get_path,p##_get_id,p##_set_id, \
    p##_get_description,p##_set_description,p##_get_workdir,p##_set_workdir, \
    p##_get_arguments,p##_set_arguments,p##_get_hotkey,p##_set_hotkey,p##_get_show,p##_set_show, \
    p##_get_icon,p##_set_icon,p##_set_relative,p##_resolve,p##_set_path
static const IShellLinkWVtbl wide_vtable={LINK_VTABLE(wide)};
static const IShellLinkAVtbl ansi_vtable={LINK_VTABLE(ansi)};

static HRESULT class_id(CLSID *out) {
    if (!out) return E_POINTER;
    *out=link_class;
    return S_OK;
}
static HRESULT link_is_dirty(ShellLink *link) {
    AcquireSRWLockShared(&link->lock);
    const BOOL dirty=link->dirty;
    ReleaseSRWLockShared(&link->lock);
    return dirty?S_OK:S_FALSE;
}
static HRESULT WINAPI file_class(IPersistFile *self,CLSID *out) {(void)self; return class_id(out);}
static HRESULT WINAPI stream_class(IPersistStream *self,CLSID *out) {(void)self; return class_id(out);}
static HRESULT WINAPI file_dirty(IPersistFile *self) {return link_is_dirty(LINK_OWNER(self,file));}
static HRESULT WINAPI stream_dirty(IPersistStream *self) {return link_is_dirty(LINK_OWNER(self,stream));}

static HRESULT apply_serialized(ShellLink *link,const BYTE *bytes,DWORD count,WCHAR *file_name) {
    LinkData parsed;
    link_init(&parsed);
    const HRESULT hr=link_parse(&parsed,bytes,count);
    if (FAILED(hr)) {
        link_destroy(&parsed);
        return hr;
    }
    AcquireSRWLockExclusive(&link->lock);
    LinkData discarded=link->data;
    WCHAR *old_name=link->file_name;
    link->data=parsed;
    link->file_name=file_name;
    link->dirty=FALSE;
    ++link->revision;
    ReleaseSRWLockExclusive(&link->lock);
    link_destroy(&discarded);
    link_free(old_name);
    return S_OK;
}

static HRESULT WINAPI file_load(IPersistFile *self,LPCOLESTR file_name,DWORD mode) {
    if (!file_name || !*file_name) return STG_E_INVALIDNAME;
    DWORD share=FILE_SHARE_READ;
    switch (mode&0x70) {
    case STGM_SHARE_EXCLUSIVE: share=0; break;
    case STGM_SHARE_DENY_READ: share=FILE_SHARE_WRITE; break;
    case STGM_SHARE_DENY_NONE: share=FILE_SHARE_READ|FILE_SHARE_WRITE; break;
    }
    WCHAR *path=NULL;
    HRESULT hr=absolute_path(file_name,&path);
    if (FAILED(hr)) return hr;
    HANDLE input=CreateFileW(path,GENERIC_READ,share,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (input==INVALID_HANDLE_VALUE) {
        hr=HRESULT_FROM_WIN32(GetLastError());
        link_free(path);
        return hr;
    }
    LARGE_INTEGER size;
    DWORD count=0;
    BYTE *bytes=NULL;
    if (!GetFileSizeEx(input,&size)) hr=HRESULT_FROM_WIN32(GetLastError());
    else if (size.QuadPart<LINK_HEADER+4 || size.QuadPart>LINK_MAX_BYTES) hr=STG_E_INVALIDHEADER;
    else if (!(bytes=link_alloc((DWORD)size.QuadPart))) hr=E_OUTOFMEMORY;
    else if (!ReadFile(input,bytes,(DWORD)size.QuadPart,&count,NULL)) hr=HRESULT_FROM_WIN32(GetLastError());
    else if (count!=(DWORD)size.QuadPart) hr=STG_E_READFAULT;
    CloseHandle(input);
    if (SUCCEEDED(hr)) hr=apply_serialized(LINK_OWNER(self,file),bytes,count,path);
    if (FAILED(hr)) link_free(path);
    link_free(bytes);
    return hr;
}

static HRESULT save_to_file(const WCHAR *path,const LinkBlock *bytes) {
    WCHAR temporary[MAX_PATH],directory[MAX_PATH];
    const DWORD length=link_text_length(path);
    if (length>=MAX_PATH) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    DWORD parent=length;
    while (parent && path[parent-1]!=L'\\' && path[parent-1]!=L'/') --parent;
    if (!parent || parent==length) return STG_E_INVALIDNAME;
    memcpy(directory,path,parent*sizeof(WCHAR));
    directory[parent]=0;
    if (!GetTempFileNameW(directory,L"lnk",0,temporary)) return HRESULT_FROM_WIN32(GetLastError());
    HRESULT hr=S_OK;
    HANDLE output=CreateFileW(temporary,GENERIC_WRITE,0,NULL,TRUNCATE_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (output==INVALID_HANDLE_VALUE) hr=HRESULT_FROM_WIN32(GetLastError());
    else {
        DWORD written=0;
        if (!WriteFile(output,bytes->bytes,bytes->size,&written,NULL)) hr=HRESULT_FROM_WIN32(GetLastError());
        else if (written!=bytes->size) hr=STG_E_MEDIUMFULL;
        else if (!FlushFileBuffers(output)) hr=HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(output);
    }
    if (SUCCEEDED(hr) && !MoveFileExW(temporary,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        hr=HRESULT_FROM_WIN32(GetLastError());
    if (FAILED(hr)) DeleteFileW(temporary);
    return hr;
}

static HRESULT WINAPI file_save(IPersistFile *self,LPCOLESTR file_name,BOOL remember) {
    ShellLink *link=LINK_OWNER(self,file);
    WCHAR *path=NULL;
    LinkBlock bytes={0};
    AcquireSRWLockShared(&link->lock);
    const ULONGLONG revision=link->revision;
    HRESULT hr=file_name?absolute_path(file_name,&path):link_copy_text(&path,link->file_name);
    if (SUCCEEDED(hr)) hr=path?link_serialize(&link->data,&bytes):STG_E_INVALIDNAME;
    ReleaseSRWLockShared(&link->lock);
    if (SUCCEEDED(hr)) hr=save_to_file(path,&bytes);
    if (SUCCEEDED(hr) && (!file_name || remember)) {
        AcquireSRWLockExclusive(&link->lock);
        if (link->revision==revision) {
            link_free(link->file_name);
            link->file_name=path;
            path=NULL;
            link->dirty=FALSE;
            ++link->revision;
        }
        ReleaseSRWLockExclusive(&link->lock);
    }
    link_free(path);
    link_free(bytes.bytes);
    return hr;
}

static HRESULT WINAPI file_completed(IPersistFile *self,LPCOLESTR file_name) {
    if (!file_name) return S_OK;
    WCHAR *path=NULL;
    const HRESULT hr=absolute_path(file_name,&path);
    if (SUCCEEDED(hr)) {
        ShellLink *link=LINK_OWNER(self,file);
        AcquireSRWLockExclusive(&link->lock);
        link_free(link->file_name);
        link->file_name=path;
        ++link->revision;
        ReleaseSRWLockExclusive(&link->lock);
    }
    return hr;
}

static HRESULT WINAPI file_current(IPersistFile *self,LPOLESTR *out) {
    if (!out) return E_POINTER;
    *out=NULL;
    ShellLink *link=LINK_OWNER(self,file);
    AcquireSRWLockShared(&link->lock);
    const BOOL current=link->file_name!=NULL;
    const WCHAR *text=current?link->file_name:L"*.lnk";
    const DWORD bytes=(link_text_length(text)+1)*sizeof(WCHAR);
    *out=CoTaskMemAlloc(bytes);
    if (*out) memcpy(*out,text,bytes);
    ReleaseSRWLockShared(&link->lock);
    return *out?(current?S_OK:S_FALSE):E_OUTOFMEMORY;
}

static const IPersistFileVtbl file_vtable={file_query,file_retain,file_release,file_class,file_dirty,file_load,
                                           file_save,file_completed,file_current};

static HRESULT stream_append(IStream *stream,LinkBlock *block,DWORD *capacity,DWORD wanted) {
    if (wanted>LINK_MAX_BYTES-block->size) return STG_E_INVALIDHEADER;
    const DWORD needed=block->size+wanted;
    if (needed>*capacity) {
        DWORD size=*capacity?*capacity:256;
        while (size<needed) size*=2;
        BYTE *bytes=link_alloc(size);
        if (!bytes) return E_OUTOFMEMORY;
        if (block->size) memcpy(bytes,block->bytes,block->size);
        link_free(block->bytes);
        block->bytes=bytes;
        *capacity=size;
    }
    ULONG copied=0;
    const HRESULT hr=IStream_Read(stream,block->bytes+block->size,wanted,&copied);
    if (FAILED(hr)) return hr;
    if (copied!=wanted) return STG_E_READFAULT;
    block->size=needed;
    return S_OK;
}

static HRESULT read_stream(IStream *stream,LinkBlock *block) {
    DWORD capacity=0;
    HRESULT hr=stream_append(stream,block,&capacity,LINK_HEADER);
    if (FAILED(hr)) return hr;
    if (link_u32(block->bytes)!=LINK_HEADER || memcmp(block->bytes+4,&link_class,sizeof(link_class)))
        return STG_E_INVALIDHEADER;
    const DWORD flags=link_u32(block->bytes+20);
    if (flags&LINK_IDLIST) {
        hr=stream_append(stream,block,&capacity,2);
        if (SUCCEEDED(hr)) hr=stream_append(stream,block,&capacity,link_u16(block->bytes+block->size-2));
    }
    if (SUCCEEDED(hr) && (flags&LINK_INFO)) {
        hr=stream_append(stream,block,&capacity,4);
        if (SUCCEEDED(hr)) {
            const DWORD size=link_u32(block->bytes+block->size-4);
            hr=size>=28?stream_append(stream,block,&capacity,size-4):STG_E_INVALIDHEADER;
        }
    }
    for (unsigned i=0;i<LINK_STRING_COUNT && SUCCEEDED(hr);++i) {
        if (!(flags&(4u<<i))) continue;
        hr=stream_append(stream,block,&capacity,2);
        if (SUCCEEDED(hr)) hr=stream_append(stream,block,&capacity,link_u16(block->bytes+block->size-2)*((flags&LINK_UNICODE)?2:1));
    }
    while (SUCCEEDED(hr)) {
        hr=stream_append(stream,block,&capacity,4);
        if (FAILED(hr)) break;
        const DWORD size=link_u32(block->bytes+block->size-4);
        if (!size) break;
        hr=size>=8?stream_append(stream,block,&capacity,size-4):STG_E_INVALIDHEADER;
    }
    return hr;
}

static HRESULT WINAPI stream_load(IPersistStream *self,IStream *input) {
    if (!input) return E_POINTER;
    LinkBlock bytes={0};
    HRESULT hr=read_stream(input,&bytes);
    if (SUCCEEDED(hr)) hr=apply_serialized(LINK_OWNER(self,stream),bytes.bytes,bytes.size,NULL);
    link_free(bytes.bytes);
    return hr;
}

static HRESULT WINAPI stream_save(IPersistStream *self,IStream *out,BOOL clear) {
    if (!out) return E_POINTER;
    ShellLink *link=LINK_OWNER(self,stream);
    LinkBlock bytes={0};
    AcquireSRWLockShared(&link->lock);
    const ULONGLONG revision=link->revision;
    HRESULT hr=link_serialize(&link->data,&bytes);
    ReleaseSRWLockShared(&link->lock);
    if (SUCCEEDED(hr)) {
        ULONG written=0;
        hr=IStream_Write(out,bytes.bytes,bytes.size,&written);
        if (SUCCEEDED(hr) && written!=bytes.size) hr=STG_E_MEDIUMFULL;
    }
    if (SUCCEEDED(hr) && clear) {
        AcquireSRWLockExclusive(&link->lock);
        if (link->revision==revision) link->dirty=FALSE;
        ReleaseSRWLockExclusive(&link->lock);
    }
    link_free(bytes.bytes);
    return hr;
}

static HRESULT WINAPI stream_size(IPersistStream *self,ULARGE_INTEGER *out) {
    if (!out) return E_POINTER;
    ShellLink *link=LINK_OWNER(self,stream);
    LinkBlock bytes={0};
    AcquireSRWLockShared(&link->lock);
    const HRESULT hr=link_serialize(&link->data,&bytes);
    ReleaseSRWLockShared(&link->lock);
    if (SUCCEEDED(hr)) out->QuadPart=bytes.size;
    link_free(bytes.bytes);
    return hr;
}

static const IPersistStreamVtbl stream_vtable={stream_query,stream_retain,stream_release,stream_class,stream_dirty,
                                               stream_load,stream_save,stream_size};

#include "guest_shell_link_datalist.inc"

typedef struct LinkFactory {IClassFactory view;LONG refs;} LinkFactory;
static ULONG WINAPI factory_retain(IClassFactory *self) {
    return (ULONG)InterlockedIncrement(&((LinkFactory *)self)->refs);
}
static ULONG WINAPI factory_release(IClassFactory *self) {
    const ULONG result=(ULONG)InterlockedDecrement(&((LinkFactory *)self)->refs);
    if (!result) {
        link_free(self);
        InterlockedDecrement(&objects);
    }
    return result;
}
static HRESULT WINAPI factory_query(IClassFactory *self,REFIID iid,void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    if (!iid) return E_INVALIDARG;
    if (!IsEqualIID(iid,&IID_IUnknown) && !IsEqualIID(iid,&IID_IClassFactory)) return E_NOINTERFACE;
    factory_retain(self);
    *out=self;
    return S_OK;
}
static HRESULT WINAPI factory_create(IClassFactory *self,IUnknown *outer,REFIID iid,void **out) {
    (void)self;
    if (!out) return E_POINTER;
    *out=NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    ShellLink *link=link_alloc(sizeof(*link));
    if (!link) return E_OUTOFMEMORY;
    link->wide.lpVtbl=(IShellLinkWVtbl *)&wide_vtable;
    link->ansi.lpVtbl=(IShellLinkAVtbl *)&ansi_vtable;
    link->file.lpVtbl=(IPersistFileVtbl *)&file_vtable;
    link->stream.lpVtbl=(IPersistStreamVtbl *)&stream_vtable;
    link->list.lpVtbl=(IShellLinkDataListVtbl *)&list_vtable;
    link->refs=1;
    InitializeSRWLock(&link->lock);
    link_init(&link->data);
    InterlockedIncrement(&objects);
    const HRESULT hr=query(link,iid,out);
    release(link);
    return hr;
}
static HRESULT WINAPI factory_lock(IClassFactory *self,BOOL lock) {
    (void)self;
    if (lock) InterlockedIncrement(&server_locks);
    else {
        LONG count=InterlockedCompareExchange(&server_locks,0,0);
        while (count) {
            const LONG previous=InterlockedCompareExchange(&server_locks,count-1,count);
            if (previous==count) break;
            count=previous;
        }
    }
    return S_OK;
}
static const IClassFactoryVtbl factory_vtable={factory_query,factory_retain,factory_release,factory_create,factory_lock};

HRESULT WINAPI DllGetClassObject(REFCLSID class_id,REFIID iid,void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    if (!class_id || !iid) return E_INVALIDARG;
    if (!IsEqualCLSID(class_id,&link_class)) return CLASS_E_CLASSNOTAVAILABLE;
    LinkFactory *factory=link_alloc(sizeof(*factory));
    if (!factory) return E_OUTOFMEMORY;
    factory->view.lpVtbl=(IClassFactoryVtbl *)&factory_vtable;
    factory->refs=1;
    InterlockedIncrement(&objects);
    const HRESULT hr=factory_query(&factory->view,iid,out);
    factory_release(&factory->view);
    return hr;
}

HRESULT WINAPI DllCanUnloadNow(void) {
    return !InterlockedCompareExchange(&objects,0,0) && !InterlockedCompareExchange(&server_locks,0,0)?S_OK:S_FALSE;
}

#include "guest_shell_view.inc"
