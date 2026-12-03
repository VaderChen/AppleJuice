/* Shell 的三種儲存區共用 COM 生命週期、客體 VARIANT 轉型及存取模式。 */
#include <shlobj.h>
// C SDK 的 HRESULT_FROM_WIN32 巨集可能重複求值；檔案與登錄作業只執行一次。
static HRESULT bag_win32_status(LSTATUS status){return HRESULT_FROM_WIN32(status);}
static const GUID bag_iid={0x55272a00,0x42cb,0x11ce,{0x81,0x35,0,0xaa,0,0x4b,0xb8,0x51}};
static const GUID bag_unknown={0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID bag_stream={12,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID bag_persist={0x37d84f60,0x42cb,0x11ce,{0x81,0x35,0,0xaa,0,0x4b,0xb8,0x51}};
static BOOL bag_equal(REFIID a,REFIID b){
    for(UINT i=0;i<sizeof(GUID);++i)if(((const BYTE*)a)[i]!=((const BYTE*)b)[i])return FALSE;
    return TRUE;
}
typedef struct BagEntry {
    struct BagEntry *next;
    LONG refs;
    VARIANT value;
    WCHAR name[];
} BagEntry;
typedef enum {BagMemory,BagRegistry,BagProfile,BagView} BagKind;
typedef struct {
    IPropertyBag iface;
    LONG refs;
    BagKind kind;
    DWORD mode;
    SRWLOCK lock;
    BagEntry *entries;
    HKEY key;
    BSTR path,section;
    PIDLIST_ABSOLUTE folder;
    LSTATUS (WINAPI *view_key)(PCIDLIST_ABSOLUTE,LPCWSTR,DWORD,LPCWSTR,BOOL,HKEY*);
} StorageBag;

static ULONG WINAPI storage_add(IPropertyBag *self){return InterlockedIncrement(&((StorageBag*)self)->refs);}
static HRESULT WINAPI storage_query(IPropertyBag *self,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if(!bag_equal(iid,&bag_unknown) && !bag_equal(iid,&bag_iid))return E_NOINTERFACE;
    storage_add(self);*out=self;return S_OK;
}
static void entry_drop(BagEntry *e){
    if(e && !InterlockedDecrement(&e->refs)){VariantClear(&e->value);CoTaskMemFree(e);}
}
static ULONG WINAPI storage_release(IPropertyBag *self){
    StorageBag *b=(StorageBag*)self;
    ULONG left=InterlockedDecrement(&b->refs);
    if(!left){
        while(b->entries){BagEntry *e=b->entries;b->entries=e->next;entry_drop(e);}
        if(b->key)RegCloseKey(b->key);
        if(b->folder)ILFree(b->folder);
        SysFreeString(b->section);SysFreeString(b->path);CoTaskMemFree(b);
    }
    return left;
}
/* 只在鎖內交換不可變記錄；VariantCopy／Clear 可呼叫客體提供的 AddRef／Release。 */
static BagEntry **entry_slot(StorageBag *b,LPCWSTR name){
    BagEntry **link=&b->entries;
    while(*link && lstrcmpiW((*link)->name,name)!=0)link=&(*link)->next;
    return link;
}
static HRESULT memory_read(StorageBag *b,LPCWSTR name,VARIANT *v){
    AcquireSRWLockExclusive(&b->lock);
    BagEntry *e=*entry_slot(b,name);
    if(e)InterlockedIncrement(&e->refs);
    ReleaseSRWLockExclusive(&b->lock);
    if(!e)return E_FAIL;
    HRESULT hr=VariantCopy(v,&e->value);entry_drop(e);return hr;
}
static HRESULT memory_write(StorageBag *b,LPCWSTR name,VARIANT *v){
    BagEntry *fresh=NULL;
    if(v->vt!=VT_EMPTY){
        SIZE_T len=(SIZE_T)lstrlenW(name);
        if(len>=(((SIZE_T)-1)-sizeof(*fresh))/sizeof(WCHAR))return E_OUTOFMEMORY;
        fresh=CoTaskMemAlloc(sizeof(*fresh)+(len+1)*sizeof(WCHAR));
        if(!fresh)return E_OUTOFMEMORY;
        fresh->refs=1;fresh->value=(VARIANT){0};
        for(SIZE_T i=0;i<=len;++i)fresh->name[i]=name[i];
        HRESULT hr=VariantCopyInd(&fresh->value,v);
        if(FAILED(hr)){entry_drop(fresh);return hr;}
    }
    AcquireSRWLockExclusive(&b->lock);
    BagEntry **slot=entry_slot(b,name),*old=*slot;
    BagEntry *next=old?old->next:NULL;
    if(fresh)fresh->next=next;
    *slot=fresh?fresh:next;
    ReleaseSRWLockExclusive(&b->lock);
    entry_drop(old);return S_OK;
}
static HRESULT registry_read(HKEY key,LPCWSTR name,VARTYPE requested,VARIANT *v){
    DWORD bytes=0,type=0;
    LSTATUS error=RegQueryValueExW(key,name,NULL,&type,NULL,&bytes);
    if(error)return bag_win32_status(error);
    for(;;){
        if((SIZE_T)bytes>((SIZE_T)-1)-sizeof(WCHAR))return E_OUTOFMEMORY;
        BYTE *data=CoTaskMemAlloc((SIZE_T)bytes+sizeof(WCHAR));
        if(!data)return E_OUTOFMEMORY;
        DWORD used=bytes;
        error=RegQueryValueExW(key,name,NULL,&type,data,&used);
        if(error==ERROR_MORE_DATA){CoTaskMemFree(data);bytes=used;continue;}
        HRESULT hr=bag_win32_status(error);
        if(!error){
            if(type==REG_DWORD && used==sizeof(DWORD))*v=(VARIANT){.vt=VT_UI4,.ulVal=*(DWORD*)data};
            else if(type==REG_SZ && !(used%sizeof(WCHAR))){
                UINT len=0;WCHAR *text=(WCHAR*)data;
                while(len<used/sizeof(WCHAR) && text[len])++len;
                v->bstrVal=SysAllocStringLen(text,len);
                if(v->bstrVal)v->vt=VT_BSTR;else hr=E_OUTOFMEMORY;
            }else if(type==REG_BINARY && requested==VT_UNKNOWN && used>=sizeof(GUID)){
                static const GUID zero={0};
                if(!bag_equal((GUID*)data,&zero))hr=E_FAIL;
                else{
                    IStream *s=SHCreateMemStream(data+sizeof(GUID),used-sizeof(GUID));
                    if(s)*v=(VARIANT){.vt=VT_UNKNOWN,.punkVal=(IUnknown*)s};else hr=E_OUTOFMEMORY;
                }
            }else hr=E_FAIL;
        }
        CoTaskMemFree(data);return hr;
    }
}
static HRESULT registry_stream(HKEY key,LPCWSTR name,IUnknown *unknown){
    if(!unknown)return E_INVALIDARG;
    IStream *s=NULL;
    HRESULT hr=IUnknown_QueryInterface(unknown,&bag_stream,(void**)&s);
    if(FAILED(hr))return hr;
    STATSTG st;
    hr=IStream_Stat(s,&st,STATFLAG_NONAME);
    if(SUCCEEDED(hr) && st.cbSize.QuadPart>MAXDWORD-sizeof(GUID))hr=STG_E_MEDIUMFULL;
    if(SUCCEEDED(hr)){
        DWORD size=st.cbSize.LowPart;
        BYTE *data=CoTaskMemAlloc(sizeof(GUID)+size);
        if(!data)hr=E_OUTOFMEMORY;
        else{
            *(GUID*)data=(GUID){0};
            hr=IStream_Seek(s,(LARGE_INTEGER){.QuadPart=0},STREAM_SEEK_SET,NULL);
            ULONG got=0;
            if(SUCCEEDED(hr) && size)hr=IStream_Read(s,data+sizeof(GUID),size,&got);
            if(SUCCEEDED(hr)){
                if(got!=size)hr=STG_E_READFAULT;
                else hr=bag_win32_status(RegSetValueExW(key,name,0,REG_BINARY,data,sizeof(GUID)+size));
            }
            CoTaskMemFree(data);
        }
    }
    IStream_Release(s);return hr;
}
static HRESULT registry_write(HKEY key,LPCWSTR name,VARIANT *v){
    if(v->vt==VT_EMPTY)return bag_win32_status(RegDeleteValueW(key,name));
    if(v->vt==VT_UNKNOWN)return registry_stream(key,name,v->punkVal);
    VARIANT tmp={0};
    switch(v->vt){
    case VT_BOOL: case VT_I1: case VT_UI1: case VT_I2: case VT_UI2: case VT_I4: case VT_UI4: case VT_INT: case VT_UINT:{
        HRESULT hr=VariantChangeType(&tmp,v,0,VT_UI4);
        if(FAILED(hr))return hr;
        return bag_win32_status(RegSetValueExW(key,name,0,REG_DWORD,(const BYTE*)&tmp.ulVal,4));
    }
    default:{
        HRESULT hr=VariantChangeType(&tmp,v,0,VT_BSTR);
        if(FAILED(hr))return hr;
        UINT len=SysStringLen(tmp.bstrVal);
        if(len>=MAXDWORD/sizeof(WCHAR))hr=E_OUTOFMEMORY;
        else hr=bag_win32_status(RegSetValueExW(key,name,0,REG_SZ,(const BYTE*)(tmp.bstrVal?tmp.bstrVal:L""),(len+1)*sizeof(WCHAR)));
        VariantClear(&tmp);return hr;
    }}
}
typedef DWORD (WINAPI *ProfileGet)(LPCWSTR,LPCWSTR,LPWSTR,DWORD,LPCWSTR);
typedef BOOL (WINAPI *ProfileSet)(LPCWSTR,LPCWSTR,LPCWSTR,LPCWSTR);
static HRESULT profile_value(StorageBag *b,LPCWSTR name,VARIANT *v,BOOL write){
    LPCWSTR section=b->section,key=name;
    BSTR own=NULL;
    for(UINT i=0;name[i];++i)if(name[i]==L'\\'){
        own=SysAllocStringLen(name,i);if(!own)return E_OUTOFMEMORY;
        section=own;key=name+i+1;break;
    }
    HRESULT hr=E_INVALIDARG;
    if(section && *key){
        HMODULE shell=GetModuleHandleW(L"shlwapi.dll");
        if(write){
            ProfileSet set=(ProfileSet)GetProcAddress(shell,MAKEINTRESOURCEA(474));
            VARIANT text={0};
            hr=v->vt==VT_EMPTY?S_OK:VariantChangeType(&text,v,0,VT_BSTR);
            if(SUCCEEDED(hr)){
                if(!set || !set(section,key,text.bstrVal,b->path))hr=E_FAIL;
                else{
                    LPCWSTR path=b->path;if(path[0] && path[1]==L':')path+=2;
                    if(!StrChrW(path,L':'))SHChangeNotify(SHCNE_UPDATEITEM,SHCNF_PATHW,b->path,NULL);
                }
            }
            VariantClear(&text);
        }else{
            ProfileGet get=(ProfileGet)GetProcAddress(shell,MAKEINTRESOURCEA(473));
            hr=E_FAIL;
            for(UINT cap=256;get;cap*=2){
                BSTR text=SysAllocStringLen(NULL,cap);if(!text){hr=E_OUTOFMEMORY;break;}
                DWORD n=get(section,key,text,cap,b->path);
                if(n && n<cap-1){
                    v->bstrVal=SysAllocStringLen(text,n);if(v->bstrVal){v->vt=VT_BSTR;hr=S_OK;}else hr=E_OUTOFMEMORY;
                }
                SysFreeString(text);
                if(n!=cap-1)break;
                if(cap>=0x20000000U){hr=E_OUTOFMEMORY;break;}
            }
        }
    }
    SysFreeString(own);return hr;
}
static HRESULT WINAPI storage_read(IPropertyBag *self,LPCOLESTR name,VARIANT *v,IErrorLog *log){
    (void)log;
    if(!v || !name)return E_INVALIDARG;
    StorageBag *b=(StorageBag*)self;VARTYPE want=v->vt;
    *v=(VARIANT){0};
    if((b->kind==BagRegistry || b->kind==BagProfile) && (b->mode&3)==STGM_WRITE)return E_ACCESSDENIED;
    HRESULT hr;
    switch(b->kind){
    case BagMemory:hr=memory_read(b,name,v);break;
    case BagRegistry:hr=registry_read(b->key,name,want,v);break;
    case BagView:{
        HKEY key;
        hr=bag_win32_status(b->view_key(b->folder,b->section,b->mode,name,FALSE,&key));
        if(SUCCEEDED(hr)){hr=registry_read(key,name,want,v);RegCloseKey(key);}
        break;
    }
    default:hr=profile_value(b,name,v,FALSE);break;
    }
    if(SUCCEEDED(hr))hr=bag_convert(v,want);
    if(FAILED(hr))VariantClear(v);
    return hr;
}
static HRESULT WINAPI storage_write(IPropertyBag *self,LPCOLESTR name,VARIANT *v){
    if(!v || !name)return E_INVALIDARG;
    StorageBag *b=(StorageBag*)self;
    if((b->kind==BagRegistry || b->kind==BagProfile) && (b->mode&3)==STGM_READ)return E_ACCESSDENIED;
    switch(b->kind){
    case BagMemory:return memory_write(b,name,v);
    case BagRegistry:return registry_write(b->key,name,v);
    case BagView:{
        HKEY key;
        HRESULT hr=bag_win32_status(b->view_key(b->folder,b->section,b->mode,name,TRUE,&key));
        if(SUCCEEDED(hr)){hr=registry_write(key,name,v);RegCloseKey(key);}
        return hr;
    }
    default:return profile_value(b,name,v,TRUE);
    }
}
static IPropertyBagVtbl const storage_methods={storage_query,storage_add,storage_release,storage_read,storage_write};
static StorageBag *new_bag(BagKind kind,DWORD mode){
    StorageBag *b=CoTaskMemAlloc(sizeof(*b));
    if(b)*b=(StorageBag){.iface={(IPropertyBagVtbl*)&storage_methods},.refs=1,.kind=kind,.mode=mode};
    return b;
}
static HRESULT expose_bag(StorageBag *b,REFIID iid,void **out,HRESULT status){
    if(SUCCEEDED(status))status=storage_query(&b->iface,iid,out);
    storage_release(&b->iface);return status;
}
__declspec(dllexport) HRESULT WINAPI BagCreateView(PCIDLIST_ABSOLUTE folder,LPCWSTR name,DWORD flags,
        REFIID iid,void **out,LSTATUS (WINAPI *open_key)(PCIDLIST_ABSOLUTE,LPCWSTR,DWORD,LPCWSTR,BOOL,HKEY*)){
    if(!out)return E_POINTER;
    *out=NULL;
    StorageBag *b=new_bag(BagView,flags);
    if(!b)return E_OUTOFMEMORY;
    if(folder)b->folder=ILCombine(NULL,folder);
    b->section=SysAllocString(name?name:L"Shell");
    b->view_key=open_key;
    return expose_bag(b,iid,out,(!folder || b->folder) && b->section?S_OK:E_OUTOFMEMORY);
}
__declspec(dllexport) HRESULT WINAPI BagCreateOnMemory(DWORD mode,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    StorageBag *b=new_bag(BagMemory,mode);return b?expose_bag(b,iid,out,S_OK):E_OUTOFMEMORY;
}
__declspec(dllexport) HRESULT WINAPI BagCreateOnRegKey(HKEY key,LPCWSTR subkey,DWORD mode,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!key || !iid || (!subkey && (mode&STGM_CREATE)))return E_INVALIDARG;
    StorageBag *b=new_bag(BagRegistry,mode);if(!b)return E_OUTOFMEMORY;
    REGSAM access=0;if((mode&3)!=STGM_WRITE)access|=KEY_READ;if((mode&3)!=STGM_READ)access|=KEY_WRITE;
    LSTATUS err=mode&STGM_CREATE?RegCreateKeyExW(key,subkey,0,NULL,0,access,NULL,&b->key,NULL):
                                 RegOpenKeyExW(key,subkey,0,access,&b->key);
    return expose_bag(b,iid,out,bag_win32_status(err));
}
__declspec(dllexport) HRESULT WINAPI BagCreateOnProfileSection(LPCWSTR file,LPCWSTR section,DWORD mode,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;if(!file || !*file || !iid)return E_INVALIDARG;
    StorageBag *b=new_bag(BagProfile,mode);if(!b)return E_OUTOFMEMORY;
    b->path=SysAllocString(file);b->section=section?SysAllocString(section):NULL;
    if(!b->path || (section && !b->section))return expose_bag(b,iid,out,E_OUTOFMEMORY);
    if(mode&STGM_CREATE){
        HANDLE h=CreateFileW(file,0,FILE_SHARE_DELETE,NULL,CREATE_NEW,FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_SYSTEM,NULL);
        if(h!=INVALID_HANDLE_VALUE){
            CloseHandle(h);
            if(!lstrcmpiW(PathFindFileNameW(file),L"desktop.ini")){
                BSTR dir=SysAllocString(file);
                if(dir && PathRemoveFileSpecW(dir))PathMakeSystemFolderW(dir);
                SysFreeString(dir);
            }
        }
    }
    DWORD attr=GetFileAttributesW(file);
    HRESULT hr=attr==INVALID_FILE_ATTRIBUTES?bag_win32_status(GetLastError()):S_OK;
    return expose_bag(b,iid,out,hr);
}
__declspec(dllexport) HRESULT WINAPI BagLoadPersisted(IUnknown *object,IPropertyBag *bag){
    if(!object)return E_FAIL;
    IPersistPropertyBag *persist=NULL;
    HRESULT hr=IUnknown_QueryInterface(object,&bag_persist,(void**)&persist);
    if(SUCCEEDED(hr) && persist){
        hr=IPersistPropertyBag_Load(persist,bag,NULL);IPersistPropertyBag_Release(persist);
    }
    return hr;
}
