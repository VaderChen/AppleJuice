#include <mapix.h>
#include <mapiaux.h>

/* 每個接收執行緒共用一個訊息視窗。佇列擁有通知內的全部資料及接收介面參考。 */
typedef struct MapiNotice {
    struct MapiNotice *next;
    IMAPIAdviseSink *sink;
    ULONG count;
    NOTIFICATION items[];
} MapiNotice;

typedef struct MapiPort {
    struct MapiPort *next;
    HWND window;
    DWORD thread;
    LONG references;
    unsigned users;
    BOOL delivering;
    MapiNotice *first,*last;
} MapiPort;

static INIT_ONCE mapi_window_once=INIT_ONCE_STATIC_INIT;
static SRWLOCK mapi_ports_lock=SRWLOCK_INIT;
static MapiPort *mapi_ports;
static UINT mapi_message;
static const WCHAR mapi_window_class[]=L"AppleJuice.MAPI.Notification";
static LRESULT CALLBACK mapi_window_proc(HWND,UINT,WPARAM,LPARAM);
enum { mapi_idle_message=WM_APP+1 };
static void dispatch_mapi_idle(MapiPort *,UINT_PTR);

static BOOL CALLBACK register_mapi_window(INIT_ONCE *once,void *parameter,void **context){
    (void)once;(void)parameter;(void)context;
    WNDCLASSW cls={.lpfnWndProc=mapi_window_proc,.hInstance=GetModuleHandleW(NULL),.lpszClassName=mapi_window_class};
    mapi_message=RegisterWindowMessageA(szMAPINotificationMsg);
    return mapi_message && RegisterClassW(&cls);
}
static void free_notice(MapiNotice *n){
    n->sink->lpVtbl->Release(n->sink);
    HeapFree(GetProcessHeap(),0,n);
}
static void port_release_memory(MapiPort *port){
    if(!InterlockedDecrement(&port->references))HeapFree(GetProcessHeap(),0,port);
}
static void retire_port(MapiPort *port){
    AcquireSRWLockExclusive(&mapi_ports_lock);
    HWND window=NULL;
    if(!port->users && !port->first && !port->delivering)window=port->window;
    ReleaseSRWLockExclusive(&mapi_ports_lock);
    if(window)DestroyWindow(window);
}
static void drop_port(MapiPort *port){
    AcquireSRWLockExclusive(&mapi_ports_lock);
    BOOL local=GetCurrentThreadId()==port->thread;
    if(!--port->users && !local && port->window)PostMessageW(port->window,mapi_message,0,0);
    ReleaseSRWLockExclusive(&mapi_ports_lock);
    if(local)retire_port(port);
    port_release_memory(port);
}
static MapiPort *current_port(void){
    if(!InitOnceExecuteOnce(&mapi_window_once,register_mapi_window,NULL,NULL))return NULL;
    DWORD thread=GetCurrentThreadId();
    AcquireSRWLockExclusive(&mapi_ports_lock);
    for(MapiPort *port=mapi_ports;port;port=port->next){
        if(port->thread==thread && port->window){
            ++port->users;InterlockedIncrement(&port->references);
            ReleaseSRWLockExclusive(&mapi_ports_lock);
            return port;
        }
    }
    ReleaseSRWLockExclusive(&mapi_ports_lock);
    MapiPort *port=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*port));
    if(!port)return NULL;
    port->thread=thread;port->references=1;port->users=1;
    if(!CreateWindowExW(0,mapi_window_class,NULL,0,0,0,0,0,HWND_MESSAGE,NULL,GetModuleHandleW(NULL),port)){
        port_release_memory(port);
        return NULL;
    }
    return port;
}
static void deliver_notices(MapiPort *port){
    AcquireSRWLockExclusive(&mapi_ports_lock);
    if(port->delivering){ReleaseSRWLockExclusive(&mapi_ports_lock);return;}
    port->delivering=TRUE;
    for(;;){
        MapiNotice *notice=port->first;
        if(!notice)break;
        port->first=notice->next;
        if(!port->first)port->last=NULL;
        ReleaseSRWLockExclusive(&mapi_ports_lock);
        notice->sink->lpVtbl->OnNotify(notice->sink,notice->count,notice->items);
        free_notice(notice);
        AcquireSRWLockExclusive(&mapi_ports_lock);
    }
    port->delivering=FALSE;
    ReleaseSRWLockExclusive(&mapi_ports_lock);
    retire_port(port);
}
static LRESULT CALLBACK mapi_window_proc(HWND window,UINT message,WPARAM word,LPARAM parameter){
    if(message==WM_NCCREATE){
        MapiPort *port=((CREATESTRUCTW *)parameter)->lpCreateParams;
        SetWindowLongPtrW(window,GWLP_USERDATA,(LONG_PTR)port);
        InterlockedIncrement(&port->references);
        AcquireSRWLockExclusive(&mapi_ports_lock);
        port->window=window;port->next=mapi_ports;mapi_ports=port;
        ReleaseSRWLockExclusive(&mapi_ports_lock);
        return TRUE;
    }
    MapiPort *port=(MapiPort *)GetWindowLongPtrW(window,GWLP_USERDATA);
    if(port && message==mapi_idle_message){
        dispatch_mapi_idle(port,word);
        return 0;
    }
    if(port && message==mapi_message){
        InterlockedIncrement(&port->references);
        deliver_notices(port);
        port_release_memory(port);
        return 0;
    }
    if(port && message==WM_NCDESTROY){
        SetWindowLongPtrW(window,GWLP_USERDATA,0);
        AcquireSRWLockExclusive(&mapi_ports_lock);
        MapiPort **link=&mapi_ports;
        while(*link && *link!=port)link=&(*link)->next;
        if(*link)*link=port->next;
        MapiNotice *notices=port->first;
        port->window=NULL;port->first=port->last=NULL;
        ReleaseSRWLockExclusive(&mapi_ports_lock);
        while(notices){MapiNotice *next=notices->next;free_notice(notices);notices=next;}
        port_release_memory(port);
    }
    return DefWindowProcW(window,message,word,parameter);
}

typedef struct {
    IMAPIAdviseSink iface;
    LONG references;
    LPNOTIFCALLBACK callback;
    void *context;
    IMAPIAdviseSink *target;
    MapiPort *port;
} MapiAdvise;
static ULONG WINAPI advise_addref(IMAPIAdviseSink *self){
    return InterlockedIncrement(&((MapiAdvise *)self)->references);
}
static ULONG WINAPI advise_release(IMAPIAdviseSink *self){
    MapiAdvise *a=(MapiAdvise *)self;
    ULONG remaining=InterlockedDecrement(&a->references);
    if(!remaining){
        if(a->port)drop_port(a->port);
        if(a->target)a->target->lpVtbl->Release(a->target);
        HeapFree(GetProcessHeap(),0,a);
    }
    return remaining;
}
static HRESULT WINAPI advise_query(IMAPIAdviseSink *self,REFIID iid,void **out){
    static const BYTE tail[]={0xc0,0,0,0,0,0,0,0x46};
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if((iid->Data1 && iid->Data1!=0x00020302) || iid->Data2 || iid->Data3)return E_NOINTERFACE;
    for(unsigned i=0;i<sizeof(tail);++i)if(iid->Data4[i]!=tail[i])return E_NOINTERFACE;
    advise_addref(self);*out=self;
    return S_OK;
}
static ULONG WINAPI advise_notify(IMAPIAdviseSink *self,ULONG count,LPNOTIFICATION items){
    MapiAdvise *a=(MapiAdvise *)self;
    if(a->callback)return (ULONG)a->callback(a->context,count,items);
    ULONG bytes=0;
    SIZE_T allocation;
    if(count>INT_MAX || FAILED(ScCountNotifications((int)count,items,&bytes)) ||
       __builtin_add_overflow(sizeof(MapiNotice),(SIZE_T)bytes,&allocation))return 0;
    MapiNotice *n=HeapAlloc(GetProcessHeap(),0,allocation);
    if(!n)return 0;
    if(FAILED(ScCopyNotifications((int)count,items,n->items,&bytes))){HeapFree(GetProcessHeap(),0,n);return 0;}
    n->next=NULL;n->count=count;n->sink=a->target;
    n->sink->lpVtbl->AddRef(n->sink);
    AcquireSRWLockExclusive(&mapi_ports_lock);
    MapiPort *p=a->port;
    if(p->window && (p->first || PostMessageW(p->window,mapi_message,0,0))){
        if(p->last)p->last->next=n;
        else p->first=n;
        p->last=n;n=NULL;
    }
    ReleaseSRWLockExclusive(&mapi_ports_lock);
    if(n)free_notice(n);
    return 0;
}
static IMAPIAdviseSinkVtbl mapi_advise_vtable={advise_query,advise_addref,advise_release,advise_notify};
static HRESULT make_advise(LPNOTIFCALLBACK callback,void *context,IMAPIAdviseSink *target,IMAPIAdviseSink **out){
    if(!out)return E_INVALIDARG;
    *out=NULL;
    if(!callback && !target)return E_INVALIDARG;
    MapiAdvise *a=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*a));
    if(!a)return E_OUTOFMEMORY;
    a->iface.lpVtbl=&mapi_advise_vtable;a->references=1;a->callback=callback;a->context=context;
    if(target){
        a->port=current_port();
        if(!a->port){HeapFree(GetProcessHeap(),0,a);return MAPI_E_INVALID_OBJECT;}
        target->lpVtbl->AddRef(target);a->target=target;
    }
    *out=&a->iface;
    return S_OK;
}
HRESULT WINAPI HrAllocAdviseSink(LPNOTIFCALLBACK callback,void *context,IMAPIAdviseSink **out){
    return make_advise(callback,context,NULL,out);
}
HRESULT WINAPI HrThisThreadAdviseSink(IMAPIAdviseSink *original,IMAPIAdviseSink **out){
    return make_advise(NULL,NULL,original,out);
}

typedef struct {
    LONG references;
    HANDLE ready,stop,thread;
    DWORD id;
    BOOL initialized;
} MapiWorker;
static void release_worker(MapiWorker *w){
    if(InterlockedDecrement(&w->references))return;
    if(w->thread)CloseHandle(w->thread);
    if(w->ready)CloseHandle(w->ready);
    if(w->stop)CloseHandle(w->stop);
    HeapFree(GetProcessHeap(),0,w);
}
static DWORD WINAPI notification_worker(void *context){
    MapiWorker *w=context;
    HRESULT com=CoInitializeEx(NULL,COINIT_MULTITHREADED);
    MapiPort *port=SUCCEEDED(com)?current_port():NULL;
    w->initialized=port!=NULL;
    SetEvent(w->ready);
    if(port){
        while(MsgWaitForMultipleObjects(1,&w->stop,FALSE,INFINITE,QS_ALLINPUT)==WAIT_OBJECT_0+1){
            MSG msg;
            while(PeekMessageW(&msg,NULL,0,0,PM_REMOVE)){
                if(msg.message==WM_QUIT){SetEvent(w->stop);break;}
                DispatchMessageW(&msg);
            }
        }
        drop_port(port);
    }
    if(SUCCEEDED(com))CoUninitialize();
    release_worker(w);
    return 0;
}
static void stop_worker(MapiWorker *w){
    SetEvent(w->stop);
    if(GetCurrentThreadId()!=w->id)WaitForSingleObject(w->thread,INFINITE);
    release_worker(w);
}
static MapiWorker *start_worker(void){
    MapiWorker *w=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*w));
    if(!w)return NULL;
    w->references=1;
    w->ready=CreateEventW(NULL,TRUE,FALSE,NULL);
    w->stop=CreateEventW(NULL,TRUE,FALSE,NULL);
    if(!w->ready || !w->stop){release_worker(w);return NULL;}
    InterlockedIncrement(&w->references);
    w->thread=CreateThread(NULL,0,notification_worker,w,0,&w->id);
    if(!w->thread){release_worker(w);release_worker(w);return NULL;}
    if(WaitForSingleObject(w->ready,INFINITE)!=WAIT_OBJECT_0 || !w->initialized){
        stop_worker(w);return NULL;
    }
    return w;
}

/* MAPIInitialize 的通知執行緒由程序共用，COM 進入與離開仍須在原呼叫執行緒成對。 */
typedef struct MapiInitCall {
    struct MapiInitCall *next;
    IMalloc *allocator;
    DWORD thread;
    BOOL com;
} MapiInitCall;
typedef struct {
    MapiPort *port;
    MapiWorker *worker;
    HKEY profiles;
} MapiRuntime;
static SRWLOCK mapi_init_lock=SRWLOCK_INIT;
static MapiInitCall *mapi_calls;
static MapiInitCall *mapi_utility_calls;
static MapiRuntime mapi_runtime;

/* 核心、工具與閒時排程器共用公開配置器，存活期間一併保有模組引用。 */
static IMalloc *acquire_mapi_allocator(void){
    typedef IMalloc *(WINAPI *GetMapiMalloc)(void);
    HMODULE module=GetModuleHandleW(L"mapi32.dll");
    if(!module)module=GetModuleHandleW(L"mapistub.dll");
    GetMapiMalloc get=module?(GetMapiMalloc)(void *)GetProcAddress(module,MAKEINTRESOURCEA(59)):NULL;
    return get?get():NULL;
}
static MapiInitCall *new_mapi_init_call(void){
    IMalloc *allocator=acquire_mapi_allocator();
    if(!allocator)return NULL;
    MapiInitCall *call=allocator->lpVtbl->Alloc(allocator,sizeof(*call));
    if(!call){allocator->lpVtbl->Release(allocator);return NULL;}
    *call=(MapiInitCall){.allocator=allocator,.thread=GetCurrentThreadId()};
    return call;
}
static void release_mapi_init_call(MapiInitCall *call){
    IMalloc *allocator=call->allocator;
    allocator->lpVtbl->Free(allocator,call);
    allocator->lpVtbl->Release(allocator);
}
SCODE WINAPI ScInitMapiUtil(ULONG flags){
    if(flags)return MAPI_E_UNKNOWN_FLAGS;
    MapiInitCall *call=new_mapi_init_call();
    if(!call)return E_OUTOFMEMORY;
    AcquireSRWLockExclusive(&mapi_init_lock);
    call->next=mapi_utility_calls;mapi_utility_calls=call;
    ReleaseSRWLockExclusive(&mapi_init_lock);
    return S_OK;
}
void WINAPI DeinitMapiUtil(void){
    AcquireSRWLockExclusive(&mapi_init_lock);
    MapiInitCall *call=mapi_utility_calls;
    if(call)mapi_utility_calls=call->next;
    ReleaseSRWLockExclusive(&mapi_init_lock);
    if(call)release_mapi_init_call(call);
}

static void release_runtime(MapiRuntime *r){
    if(r->worker)stop_worker(r->worker);
    if(r->port)drop_port(r->port);
    if(r->profiles)RegCloseKey(r->profiles);
}
static HRESULT create_runtime(ULONG flags,MapiRuntime *r){
    static const WCHAR path[]=L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Windows Messaging Subsystem\\Profiles";
    if(RegCreateKeyExW(HKEY_CURRENT_USER,path,0,NULL,0,KEY_READ|KEY_WRITE,NULL,&r->profiles,NULL)!=ERROR_SUCCESS)
        return flags&MAPI_NT_SERVICE?MAPI_E_TOO_COMPLEX:MAPI_E_NOT_INITIALIZED;
    if(flags&MAPI_MULTITHREAD_NOTIFICATIONS)r->worker=start_worker();
    else r->port=current_port();
    return r->port || r->worker?S_OK:MAPI_E_INVALID_OBJECT;
}
HRESULT WINAPI MAPIInitialize(void *params){
    const MAPIINIT_0 *options=params;
    if(options && (IsBadReadPtr(options,sizeof(*options)) || options->ulVersion!=MAPI_INIT_VERSION))return E_INVALIDARG;
    const ULONG flags=options?options->ulFlags:0;
    if(flags&~(MAPI_MULTITHREAD_NOTIFICATIONS|MAPI_NT_SERVICE|MAPI_NO_COINIT))return MAPI_E_UNKNOWN_FLAGS;
    MapiInitCall *call=new_mapi_init_call();
    if(!call)return E_OUTOFMEMORY;
    if(!(flags&MAPI_NO_COINIT)){
        HRESULT hr=CoInitialize(NULL);
        if(FAILED(hr) && hr!=RPC_E_CHANGED_MODE){release_mapi_init_call(call);return hr;}
        call->com=SUCCEEDED(hr);
    }
    MapiRuntime candidate={0};
    HRESULT hr=S_OK;
    AcquireSRWLockExclusive(&mapi_init_lock);
    if(!mapi_calls){
        ReleaseSRWLockExclusive(&mapi_init_lock);
        hr=create_runtime(flags,&candidate);
        AcquireSRWLockExclusive(&mapi_init_lock);
        if(mapi_calls)hr=S_OK;
        else if(SUCCEEDED(hr)){mapi_runtime=candidate;candidate=(MapiRuntime){0};}
    }
    if(SUCCEEDED(hr)){call->next=mapi_calls;mapi_calls=call;}
    ReleaseSRWLockExclusive(&mapi_init_lock);
    release_runtime(&candidate);
    if(FAILED(hr)){if(call->com)CoUninitialize();release_mapi_init_call(call);}
    return hr;
}
void WINAPI MAPIUninitialize(void){
    MapiRuntime retired={0};
    DWORD thread=GetCurrentThreadId();
    AcquireSRWLockExclusive(&mapi_init_lock);
    MapiInitCall **link=&mapi_calls;
    while(*link && (*link)->thread!=thread)link=&(*link)->next;
    MapiInitCall *call=*link;
    if(call){
        *link=call->next;
        if(!mapi_calls){retired=mapi_runtime;mapi_runtime=(MapiRuntime){0};}
    }
    ReleaseSRWLockExclusive(&mapi_init_lock);
    release_runtime(&retired);
    if(call){if(call->com)CoUninitialize();release_mapi_init_call(call);}
}
HRESULT WINAPI HrDispatchNotifications(ULONG flags){
    if(flags)return MAPI_E_UNKNOWN_FLAGS;
    AcquireSRWLockShared(&mapi_init_lock);
    BOOL initialized=mapi_calls!=NULL;
    ReleaseSRWLockShared(&mapi_init_lock);
    if(!initialized)return MAPI_E_NOT_INITIALIZED;
    MSG msg;
    if(PeekMessageW(&msg,NULL,WM_QUERYENDSESSION,WM_QUERYENDSESSION,PM_NOREMOVE) ||
       PeekMessageW(&msg,NULL,WM_ENDSESSION,WM_ENDSESSION,PM_NOREMOVE) ||
       PeekMessageW(&msg,NULL,WM_QUIT,WM_QUIT,PM_NOREMOVE))return MAPI_E_USER_CANCEL;
    while(PeekMessageW(&msg,NULL,mapi_message,mapi_message,PM_REMOVE)){
        if(msg.message==WM_QUIT){PostQuitMessage((int)msg.wParam);return MAPI_E_USER_CANCEL;}
        DispatchMessageW(&msg);
    }
    return S_OK;
}

#include "guest_mapi_idle.inc"
