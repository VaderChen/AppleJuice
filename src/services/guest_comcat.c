// 標準 COM 元件類別管理員，登錄與查詢一律使用呼叫程序的 HKCR 視圖。
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <comcat.h>
#include <stdint.h>
#include <string.h>

static const WCHAR classes[]=L"CLSID", categories[]=L"Component Categories";
static const WCHAR implemented[]=L"Implemented Categories", required[]=L"Required Categories";
static volatile LONG live_objects,server_locks;

static BOOL equal(REFGUID a,REFGUID b) { return IsEqualGUID(a,b); }
static void guid_key(WCHAR *path,const WCHAR *root,REFGUID id) {
    lstrcpyW(path,root);
    lstrcatW(path,L"\\");
    StringFromGUID2(id,path+lstrlenW(path),39);
}
static void locale_name(WCHAR name[9],LCID locale) {
    WCHAR reversed[8];unsigned n=0;
    do { reversed[n++]=L"0123456789ABCDEF"[locale&15];locale>>=4; } while(locale);
    for(unsigned i=0;i<n;++i)name[i]=reversed[n-1-i];
    name[n]=0;
}
static HRESULT members(REFCLSID cls,ULONG count,const CATID *ids,const WCHAR *group,BOOL add) {
    if(!cls || (count && !ids))return E_POINTER;
    WCHAR path[112];guid_key(path,classes,cls);lstrcatW(path,L"\\");lstrcatW(path,group);
    HKEY key;LONG err=add?RegCreateKeyExW(HKEY_CLASSES_ROOT,path,0,NULL,0,KEY_WRITE,NULL,&key,NULL):
                           RegOpenKeyExW(HKEY_CLASSES_ROOT,path,0,KEY_WRITE,&key);
    if(!add && err==ERROR_FILE_NOT_FOUND)return S_OK;
    if(err)return HRESULT_FROM_WIN32(err);
    for(ULONG i=0;i<count;++i){
        WCHAR name[39];StringFromGUID2(ids+i,name,39);
        if(add){HKEY child;err=RegCreateKeyExW(key,name,0,NULL,0,KEY_WRITE,NULL,&child,NULL);if(!err)RegCloseKey(child);}
        else {err=RegDeleteKeyW(key,name);if(err==ERROR_FILE_NOT_FOUND)err=0;}
        if(err)break;
    }
    RegCloseKey(key);return HRESULT_FROM_WIN32(err);
}
typedef struct { ICatRegister reg; ICatInformation info; LONG refs; } Manager;
static HRESULT manager_query(Manager *m,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(equal(iid,&IID_ICatInformation))*out=&m->info;
    else if(equal(iid,&IID_IUnknown)||equal(iid,&IID_ICatRegister))*out=&m->reg;
    else return E_NOINTERFACE;
    InterlockedIncrement(&m->refs);return S_OK;
}
static ULONG manager_release(Manager *m) {
    ULONG n=InterlockedDecrement(&m->refs);
    if(!n){HeapFree(GetProcessHeap(),0,m);InterlockedDecrement(&live_objects);}
    return n;
}
#define MANAGER_UNKNOWN(T,field,prefix) \
static HRESULT WINAPI prefix##_query(T *p,REFIID id,void **out){return manager_query(CONTAINING_RECORD(p,Manager,field),id,out);} \
static ULONG WINAPI prefix##_add(T *p){return InterlockedIncrement(&CONTAINING_RECORD(p,Manager,field)->refs);} \
static ULONG WINAPI prefix##_release(T *p){return manager_release(CONTAINING_RECORD(p,Manager,field));}
MANAGER_UNKNOWN(ICatRegister,reg,reg)
MANAGER_UNKNOWN(ICatInformation,info,info)
static HRESULT WINAPI register_categories(ICatRegister *p,ULONG count,CATEGORYINFO *items) {
    (void)p;if(count && !items)return E_POINTER;
    for(ULONG i=0;i<count;++i){
        WCHAR path[80],name[9];guid_key(path,categories,&items[i].catid);locale_name(name,items[i].lcid);
        unsigned length=0;while(length<128 && items[i].szDescription[length])++length;
        if(length==128)return E_INVALIDARG;
        HKEY key;LONG err=RegCreateKeyExW(HKEY_CLASSES_ROOT,path,0,NULL,0,KEY_WRITE,NULL,&key,NULL);
        if(err)return HRESULT_FROM_WIN32(err);
        err=RegSetValueExW(key,name,0,REG_SZ,(const BYTE *)items[i].szDescription,2*(length+1));
        RegCloseKey(key);if(err)return HRESULT_FROM_WIN32(err);
    }
    return S_OK;
}
static HRESULT WINAPI unregister_categories(ICatRegister *p,ULONG count,CATID *ids) {
    (void)p;if(count && !ids)return E_POINTER;
    for(ULONG i=0;i<count;++i){
        WCHAR path[80];guid_key(path,categories,ids+i);
        LONG err=RegDeleteKeyW(HKEY_CLASSES_ROOT,path);
        if(err && err!=ERROR_FILE_NOT_FOUND)return HRESULT_FROM_WIN32(err);
    }
    return S_OK;
}
#define MEMBERS_METHOD(name,group,add) \
static HRESULT WINAPI name(ICatRegister *p,REFCLSID cls,ULONG n,CATID *ids){(void)p;return members(cls,n,ids,group,add);}
MEMBERS_METHOD(add_impl,implemented,TRUE)
MEMBERS_METHOD(remove_impl,implemented,FALSE)
MEMBERS_METHOD(add_req,required,TRUE)
MEMBERS_METHOD(remove_req,required,FALSE)
static ICatRegisterVtbl reg_table={reg_query,reg_add,reg_release,register_categories,unregister_categories,add_impl,remove_impl,add_req,remove_req};

static HRESULT description(REFCATID id,LCID locale,LPWSTR *out) {
    if(!out)return E_POINTER;
    *out=NULL;if(!id)return E_INVALIDARG;
    WCHAR path[80],name[9];guid_key(path,categories,id);locale_name(name,locale);
    HKEY key;LONG err=RegOpenKeyExW(HKEY_CLASSES_ROOT,path,0,KEY_READ,&key);
    if(err)return err==ERROR_FILE_NOT_FOUND?CAT_E_CATIDNOEXIST:HRESULT_FROM_WIN32(err);
    DWORD size=0,type=0;
    err=RegQueryValueExW(key,name,NULL,&type,NULL,&size);
    HRESULT hr=CAT_E_NODESCRIPTION;
    if(!err && type==REG_SZ && size<=256 && !(size&1)){
        WCHAR *value=CoTaskMemAlloc(size+2);
        if(!value)hr=E_OUTOFMEMORY;
        else {
            err=RegQueryValueExW(key,name,NULL,&type,(BYTE *)value,&size);
            if(!err && type==REG_SZ){value[size/2]=0;*out=value;hr=S_OK;}
            else CoTaskMemFree(value);
        }
    }
    RegCloseKey(key);return hr;
}
static HRESULT WINAPI get_description(ICatInformation *p,REFCATID id,LCID locale,LPWSTR *out){
    (void)p;return description(id,locale,out);
}

// 列舉器保留建立時的快照；Clone 共用不可變資料，位置則各自獨立。
typedef struct { LONG refs;ULONG count,capacity;SIZE_T stride;BYTE *data; } Snapshot;
typedef struct { union { IEnumGUID guid;IEnumCATEGORYINFO category; } iface;LONG refs;ULONG pos;Snapshot *rows; } Cursor;
static Snapshot *snapshot(SIZE_T stride) {
    Snapshot *s=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*s));
    if(s){s->refs=1;s->stride=stride;}return s;
}
static void drop_snapshot(Snapshot *s) {
    if(!InterlockedDecrement(&s->refs)){
        if(s->data)HeapFree(GetProcessHeap(),0,s->data);
        HeapFree(GetProcessHeap(),0,s);
    }
}
static HRESULT append_row(Snapshot *s,const void *row) {
    if(s->count==s->capacity){
        ULONG n=s->capacity?s->capacity*2:8;
        if(n<=s->capacity || n>SIZE_MAX/s->stride)return E_OUTOFMEMORY;
        BYTE *data=s->data?HeapReAlloc(GetProcessHeap(),0,s->data,n*s->stride):HeapAlloc(GetProcessHeap(),0,n*s->stride);
        if(!data)return E_OUTOFMEMORY;
        s->data=data;s->capacity=n;
    }
    memcpy(s->data+s->stride*s->count,row,s->stride);++s->count;return S_OK;
}
static HRESULT new_cursor(Snapshot *s,ULONG pos,void **out);
static HRESULT cursor_query(Cursor *c,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    const IID *type=c->rows->stride==sizeof(GUID)?&IID_IEnumGUID:&IID_IEnumCATEGORYINFO;
    if(!equal(iid,&IID_IUnknown) && !equal(iid,type))return E_NOINTERFACE;
    *out=c;InterlockedIncrement(&c->refs);return S_OK;
}
static ULONG cursor_release(Cursor *c){
    ULONG n=InterlockedDecrement(&c->refs);
    if(!n){drop_snapshot(c->rows);HeapFree(GetProcessHeap(),0,c);InterlockedDecrement(&live_objects);}
    return n;
}
static HRESULT cursor_next(Cursor *c,ULONG count,void *out,ULONG *fetched) {
    if(fetched)*fetched=0;
    if(!out || (!fetched && count!=1))return E_POINTER;
    ULONG n=c->rows->count-c->pos;if(n>count)n=count;
    if(n)memcpy(out,c->rows->data+c->pos*c->rows->stride,n*c->rows->stride);
    c->pos+=n;if(fetched)*fetched=n;return n==count?S_OK:S_FALSE;
}
static HRESULT cursor_skip(Cursor *c,ULONG count) {
    if(count>c->rows->count-c->pos){c->pos=c->rows->count;return S_FALSE;}
    c->pos+=count;return S_OK;
}
#define CURSOR_METHODS(T,R,n) \
static HRESULT WINAPI n##_qi(T *p,REFIID id,void **out){return cursor_query((Cursor *)p,id,out);} \
static ULONG WINAPI n##_add(T *p){return InterlockedIncrement(&((Cursor *)p)->refs);} \
static ULONG WINAPI n##_release(T *p){return cursor_release((Cursor *)p);} \
static HRESULT WINAPI n##_next(T *p,ULONG k,R *out,ULONG *got){return cursor_next((Cursor *)p,k,out,got);} \
static HRESULT WINAPI n##_skip(T *p,ULONG k){return cursor_skip((Cursor *)p,k);} \
static HRESULT WINAPI n##_reset(T *p){((Cursor *)p)->pos=0;return S_OK;} \
static HRESULT WINAPI n##_clone(T *p,T **out){return new_cursor(((Cursor *)p)->rows,((Cursor *)p)->pos,(void **)out);} \
static T##Vtbl n##_table={n##_qi,n##_add,n##_release,n##_next,n##_skip,n##_reset,n##_clone};
CURSOR_METHODS(IEnumGUID,GUID,eg)
CURSOR_METHODS(IEnumCATEGORYINFO,CATEGORYINFO,ec)
static HRESULT new_cursor(Snapshot *s,ULONG pos,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    Cursor *c=HeapAlloc(GetProcessHeap(),0,sizeof(*c));if(!c)return E_OUTOFMEMORY;
    if(s->stride==sizeof(GUID))c->iface.guid.lpVtbl=&eg_table;else c->iface.category.lpVtbl=&ec_table;
    c->rows=s;c->refs=1;c->pos=pos;InterlockedIncrement(&s->refs);InterlockedIncrement(&live_objects);*out=c;return S_OK;
}
static HRESULT read_guid(HKEY key,DWORD index,GUID *id) {
    WCHAR name[256];DWORD size=256;
    LONG err=RegEnumKeyExW(key,index,name,&size,NULL,NULL,NULL,NULL);
    if(err==ERROR_NO_MORE_ITEMS)return S_FALSE;
    if(err)return HRESULT_FROM_WIN32(err);
    // 登錄檔也可能包含一般名稱，僅解析完整的 GUID，不以 ProgID 建立新類別。
    if(size!=38 || name[0]!=L'{' || name[37]!=L'}')return E_INVALIDARG;
    return SUCCEEDED(CLSIDFromString(name,id))?S_OK:E_INVALIDARG;
}
typedef struct { ULONG ni,nr;const CATID *impl,*req; } Filter;
static BOOL valid_filter(const Filter *f) {
    return f->ni && (f->ni==ULONG_MAX || f->impl) && (!f->nr || f->nr==ULONG_MAX || f->req);
}
static HRESULT matches(REFCLSID cls,const Filter *f) {
    WCHAR path[96];guid_key(path,classes,cls);
    HKEY root;LONG err=RegOpenKeyExW(HKEY_CLASSES_ROOT,path,0,KEY_READ,&root);
    if(err)return err==ERROR_FILE_NOT_FOUND?S_FALSE:HRESULT_FROM_WIN32(err);
    HRESULT hr=S_OK;
    for(ULONG i=0;f->ni!=ULONG_MAX && i<f->ni;++i){
        guid_key(path,implemented,f->impl+i);HKEY child;
        err=RegOpenKeyExW(root,path,0,KEY_READ,&child);
        if(err){hr=err==ERROR_FILE_NOT_FOUND?S_FALSE:HRESULT_FROM_WIN32(err);break;}
        RegCloseKey(child);
    }
    if(hr==S_OK && f->nr!=ULONG_MAX){
        HKEY key;err=RegOpenKeyExW(root,required,0,KEY_READ,&key);
        if(!err){
            for(DWORD index=0;;++index){
                GUID candidate;HRESULT item=read_guid(key,index,&candidate);
                if(item==S_FALSE)break;
                if(item==E_INVALIDARG)continue;
                if(FAILED(item)){hr=item;break;}
                ULONG i=0;while(i<f->nr && !equal(&candidate,f->req+i))++i;
                if(i==f->nr){hr=S_FALSE;break;}
            }
            RegCloseKey(key);
        }else if(err!=ERROR_FILE_NOT_FOUND)hr=HRESULT_FROM_WIN32(err);
    }
    RegCloseKey(root);return hr;
}
static HRESULT enumerate(const WCHAR *path,LCID locale,const Filter *filter,BOOL descriptions,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(filter && !valid_filter(filter))return E_INVALIDARG;
    Snapshot *rows=snapshot(descriptions?sizeof(CATEGORYINFO):sizeof(GUID));
    if(!rows)return E_OUTOFMEMORY;
    HKEY key;LONG err=RegOpenKeyExW(HKEY_CLASSES_ROOT,path,0,KEY_READ,&key);
    HRESULT hr=S_OK;
    if(!err){
        for(DWORD index=0;;++index){
            GUID id;hr=read_guid(key,index,&id);
            if(hr==S_FALSE){hr=S_OK;break;}
            if(hr==E_INVALIDARG)continue;
            if(FAILED(hr))break;
            if(filter){
                hr=matches(&id,filter);if(hr==S_FALSE)continue;if(FAILED(hr))break;
            }
            if(descriptions){
                CATEGORYINFO item={0};LPWSTR text=NULL;hr=description(&id,locale,&text);
                if(hr==CAT_E_NODESCRIPTION || hr==CAT_E_CATIDNOEXIST)continue;
                if(FAILED(hr))break;
                item.catid=id;item.lcid=locale;lstrcpynW(item.szDescription,text,128);CoTaskMemFree(text);
                hr=append_row(rows,&item);
            }else hr=append_row(rows,&id);
            if(FAILED(hr))break;
        }
        RegCloseKey(key);
    }else if(err!=ERROR_FILE_NOT_FOUND)hr=HRESULT_FROM_WIN32(err);
    if(SUCCEEDED(hr))hr=new_cursor(rows,0,out);
    drop_snapshot(rows);return hr;
}
static HRESULT WINAPI enum_categories(ICatInformation *p,LCID locale,IEnumCATEGORYINFO **out){
    (void)p;return enumerate(categories,locale,NULL,TRUE,(void **)out);
}
static HRESULT WINAPI enum_classes(ICatInformation *p,ULONG ni,const CATID impl[],ULONG nr,const CATID req[],IEnumGUID **out){
    (void)p;Filter f={ni,nr,impl,req};return enumerate(classes,0,&f,FALSE,(void **)out);
}
static HRESULT WINAPI is_class(ICatInformation *p,REFCLSID cls,ULONG ni,const CATID impl[],ULONG nr,const CATID req[]){
    (void)p;Filter f={ni,nr,impl,req};return cls && valid_filter(&f)?matches(cls,&f):E_INVALIDARG;
}
static HRESULT class_categories(REFCLSID cls,const WCHAR *group,IEnumGUID **out) {
    if(!cls || !out)return E_POINTER;
    WCHAR path[96];guid_key(path,classes,cls);lstrcatW(path,L"\\");lstrcatW(path,group);
    return enumerate(path,0,NULL,FALSE,(void **)out);
}
static HRESULT WINAPI enum_impl(ICatInformation *p,REFCLSID cls,IEnumGUID **out){(void)p;return class_categories(cls,implemented,out);}
static HRESULT WINAPI enum_req(ICatInformation *p,REFCLSID cls,IEnumGUID **out){(void)p;return class_categories(cls,required,out);}
static ICatInformationVtbl info_table={info_query,info_add,info_release,enum_categories,get_description,enum_classes,is_class,enum_impl,enum_req};

static HRESULT WINAPI factory_query(IClassFactory *self,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;if(!equal(iid,&IID_IUnknown) && !equal(iid,&IID_IClassFactory))return E_NOINTERFACE;
    *out=self;InterlockedIncrement(&live_objects);return S_OK;
}
static ULONG WINAPI factory_add(IClassFactory *self){(void)self;return InterlockedIncrement(&live_objects);}
static ULONG WINAPI factory_release(IClassFactory *self){(void)self;return InterlockedDecrement(&live_objects);}
static HRESULT WINAPI factory_create(IClassFactory *self,IUnknown *outer,REFIID iid,void **out) {
    (void)self;if(!out)return E_POINTER;
    *out=NULL;if(outer)return CLASS_E_NOAGGREGATION;
    Manager *m=HeapAlloc(GetProcessHeap(),0,sizeof(*m));if(!m)return E_OUTOFMEMORY;
    m->reg.lpVtbl=&reg_table;m->info.lpVtbl=&info_table;m->refs=1;InterlockedIncrement(&live_objects);
    HRESULT hr=manager_query(m,iid,out);manager_release(m);return hr;
}
static HRESULT WINAPI lock_server(IClassFactory *self,BOOL lock){
    (void)self;
    if(lock)InterlockedIncrement(&server_locks);
    else {
        LONG n;
        do {n=InterlockedCompareExchange(&server_locks,0,0);if(!n)return S_FALSE;}
        while(InterlockedCompareExchange(&server_locks,n-1,n)!=n);
    }
    return S_OK;
}
static IClassFactoryVtbl factory_table={factory_query,factory_add,factory_release,factory_create,lock_server};
static IClassFactory factory={&factory_table};
HRESULT WINAPI DllGetClassObject(REFCLSID cls,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=NULL;if(!equal(cls,&CLSID_StdComponentCategoriesMgr))return CLASS_E_CLASSNOTAVAILABLE;
    return factory_query(&factory,iid,out);
}
HRESULT WINAPI DllCanUnloadNow(void){
    return !InterlockedCompareExchange(&live_objects,0,0) && !InterlockedCompareExchange(&server_locks,0,0)?S_OK:S_FALSE;
}
static const WCHAR server_key[]=L"CLSID\\{0002E005-0000-0000-C000-000000000046}\\InprocServer32";
static const WCHAR manager_key[]=L"CLSID\\{0002E005-0000-0000-C000-000000000046}";
HRESULT WINAPI DllRegisterServer(void){
    HKEY key;LONG err=RegCreateKeyExW(HKEY_CLASSES_ROOT,server_key,0,NULL,0,KEY_WRITE,NULL,&key,NULL);
    if(err)return HRESULT_FROM_WIN32(err);
    err=RegSetValueExW(key,NULL,0,REG_SZ,(const BYTE *)L"comcat.dll",sizeof(L"comcat.dll"));
    if(!err)err=RegSetValueExW(key,L"ThreadingModel",0,REG_SZ,(const BYTE *)L"Both",sizeof(L"Both"));
    RegCloseKey(key);return HRESULT_FROM_WIN32(err);
}
HRESULT WINAPI DllUnregisterServer(void){
    HKEY key;LONG err=RegOpenKeyExW(HKEY_CLASSES_ROOT,server_key,0,KEY_READ|KEY_SET_VALUE,&key);
    if(err==ERROR_FILE_NOT_FOUND)return S_OK;
    if(err)return HRESULT_FROM_WIN32(err);
    WCHAR name[32];DWORD size=sizeof(name),type=0;
    err=RegQueryValueExW(key,NULL,NULL,&type,(BYTE *)name,&size);
    if(err || type!=REG_SZ || size!=sizeof(L"comcat.dll") || name[size/2-1] || lstrcmpiW(name,L"comcat.dll")){
        RegCloseKey(key);
        return err==ERROR_FILE_NOT_FOUND || err==ERROR_MORE_DATA?S_OK:HRESULT_FROM_WIN32(err);
    }
    err=RegDeleteValueW(key,NULL);
    if(!err){
        size=sizeof(name);
        LONG model=RegQueryValueExW(key,L"ThreadingModel",NULL,&type,(BYTE *)name,&size);
        if(!model && type==REG_SZ && size==sizeof(L"Both") && !name[size/2-1] && !lstrcmpiW(name,L"Both"))
            err=RegDeleteValueW(key,L"ThreadingModel");
        else if(model!=ERROR_MORE_DATA && model!=ERROR_FILE_NOT_FOUND)err=model;
    }
    DWORD subkeys=0,values=0;
    if(!err)err=RegQueryInfoKeyW(key,NULL,NULL,NULL,&subkeys,NULL,NULL,&values,NULL,NULL,NULL,NULL);
    RegCloseKey(key);
    if(err || subkeys || values)return HRESULT_FROM_WIN32(err);
    err=RegDeleteKeyW(HKEY_CLASSES_ROOT,server_key);
    if(!err && !RegOpenKeyExW(HKEY_CLASSES_ROOT,manager_key,0,KEY_READ,&key)){
        LONG info=RegQueryInfoKeyW(key,NULL,NULL,NULL,&subkeys,NULL,NULL,&values,NULL,NULL,NULL,NULL);
        RegCloseKey(key);if(!info && !subkeys && !values)(void)RegDeleteKeyW(HKEY_CLASSES_ROOT,manager_key);
    }
    return HRESULT_FROM_WIN32(err);
}
