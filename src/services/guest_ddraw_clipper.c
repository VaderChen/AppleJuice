// 裁切器在客體內持有 COM 介面與 GDI 區域。視窗模式每次向 GDI 取得螢幕座標的系統區域。
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <ddraw.h>
#include <stddef.h>
#include <stdint.h>

static LONG ddraw_objects;

typedef struct {
    IDirectDrawClipper iface;
    LONG refs;
    SRWLOCK lock;
    BOOL initialized;
    HWND window;
    HRGN manual,observed;
} Clipper;

static ULONG WINAPI add_ref(IDirectDrawClipper *self) {
    return InterlockedIncrement(&((Clipper *)self)->refs);
}
static ULONG WINAPI release(IDirectDrawClipper *self) {
    Clipper *clip=(Clipper *)self;
    ULONG count=InterlockedDecrement(&clip->refs);
    if(!count){
        if(clip->manual)DeleteObject(clip->manual);
        if(clip->observed)DeleteObject(clip->observed);
        HeapFree(GetProcessHeap(),0,clip);
        InterlockedDecrement(&ddraw_objects);
    }
    return count;
}
static HRESULT WINAPI query(IDirectDrawClipper *self,REFIID iid,void **output) {
    if(!output)return E_POINTER;
    *output=NULL;
    if(!iid)return DDERR_INVALIDPARAMS;
    if(__builtin_memcmp(iid,&IID_IUnknown,sizeof(*iid)) && __builtin_memcmp(iid,&IID_IDirectDrawClipper,sizeof(*iid)))return E_NOINTERFACE;
    add_ref(self);
    *output=self;
    return DD_OK;
}
static HRGN window_region(HWND window) {
    HDC dc=GetDCEx(window,NULL,DCX_CACHE|DCX_CLIPSIBLINGS);
    if(!dc)return NULL;
    HRGN region=CreateRectRgn(0,0,0,0);
    if(region && GetRandomRgn(dc,region,SYSRGN)!=1){
        DeleteObject(region);
        region=NULL;
    }
    ReleaseDC(window,dc);
    return region;
}
static HRESULT copy_region(HRGN region,RECT *rect,RGNDATA *data,DWORD *bytes) {
    HRGN intersection=NULL;
    HRESULT result=DDERR_GENERIC;
    if(rect){
        intersection=CreateRectRgnIndirect(rect);
        if(!intersection)return DDERR_OUTOFMEMORY;
        if(CombineRgn(intersection,region,intersection,RGN_AND)==ERROR)goto done;
        region=intersection;
    }
    DWORD required=GetRegionData(region,0,NULL);
    if(!required)goto done;
    if(data && *bytes<required){
        result=DDERR_REGIONTOOSMALL;
    }else if(!data || GetRegionData(region,required,data)==required){
        result=DD_OK;
    }
    *bytes=required;
done:
    if(intersection)DeleteObject(intersection);
    return result;
}
static HRESULT WINAPI get_list(IDirectDrawClipper *self,RECT *rect,RGNDATA *data,DWORD *bytes) {
    if(!bytes)return DDERR_INVALIDPARAMS;
    Clipper *clip=(Clipper *)self;
    AcquireSRWLockShared(&clip->lock);
    HRGN region=clip->window?window_region(clip->window):clip->manual;
    HRESULT result=region?copy_region(region,rect,data,bytes):(clip->window?DDERR_GENERIC:DDERR_NOCLIPLIST);
    if(clip->window && region)DeleteObject(region);
    ReleaseSRWLockShared(&clip->lock);
    return result;
}
static HRESULT WINAPI get_window(IDirectDrawClipper *self,HWND *output) {
    if(!output)return DDERR_INVALIDPARAMS;
    Clipper *clip=(Clipper *)self;
    AcquireSRWLockShared(&clip->lock);
    *output=clip->window;
    ReleaseSRWLockShared(&clip->lock);
    return DD_OK;
}
static HRESULT WINAPI initialize(IDirectDrawClipper *self,IDirectDraw *owner,DWORD flags) {
    (void)owner;
    if(flags)return DDERR_INVALIDPARAMS;
    Clipper *clip=(Clipper *)self;
    AcquireSRWLockExclusive(&clip->lock);
    HRESULT hr=clip->initialized?DDERR_ALREADYINITIALIZED:DD_OK;
    clip->initialized=TRUE;
    ReleaseSRWLockExclusive(&clip->lock);
    return hr;
}
static HRESULT WINAPI list_changed(IDirectDrawClipper *self,BOOL *changed) {
    if(!changed)return DDERR_INVALIDPARAMS;
    Clipper *clip=(Clipper *)self;
    AcquireSRWLockExclusive(&clip->lock);
    HRESULT result=DD_OK;
    if(!clip->window){
        *changed=FALSE;
    }else{
        HRGN current=window_region(clip->window);
        if(current){
            *changed=!clip->observed || !EqualRgn(clip->observed,current);
            if(clip->observed)DeleteObject(clip->observed);
            clip->observed=current;
        }else result=DDERR_GENERIC;
    }
    ReleaseSRWLockExclusive(&clip->lock);
    return result;
}
static HRESULT WINAPI set_list(IDirectDrawClipper *self,RGNDATA *data,DWORD flags) {
    if(flags)return DDERR_INVALIDPARAMS;
    Clipper *clip=(Clipper *)self;
    AcquireSRWLockExclusive(&clip->lock);
    HRESULT result=DD_OK;
    HRGN next=NULL;
    if(clip->window){
        result=DDERR_CLIPPERISUSINGHWND;
    }else if(data){
        const RGNDATAHEADER *header=&data->rdh;
        if(header->dwSize!=sizeof(*header) || header->iType!=RDH_RECTANGLES ||
           header->nCount>(UINT32_MAX-sizeof(*header))/sizeof(RECT)){
            result=DDERR_INVALIDCLIPLIST;
        }else{
            DWORD payload=header->nCount*sizeof(RECT);
            if(header->nRgnSize) {
                if(header->nRgnSize<payload || header->nRgnSize>UINT32_MAX-sizeof(*header))
                    result=DDERR_INVALIDCLIPLIST;
                payload=header->nRgnSize;
            }
            if(SUCCEEDED(result) && !(next=ExtCreateRegion(NULL,sizeof(*header)+payload,data)))
                result=GetLastError()==ERROR_NOT_ENOUGH_MEMORY?DDERR_OUTOFMEMORY:DDERR_INVALIDCLIPLIST;
        }
    }
    if(SUCCEEDED(result)){
        if(clip->manual)DeleteObject(clip->manual);
        clip->manual=next;
    }
    ReleaseSRWLockExclusive(&clip->lock);
    return result;
}
static HRESULT WINAPI set_window(IDirectDrawClipper *self,DWORD flags,HWND window) {
    if(flags || (window && !IsWindow(window)))return DDERR_INVALIDPARAMS;
    Clipper *clip=(Clipper *)self;
    AcquireSRWLockExclusive(&clip->lock);
    if(clip->window!=window){
        clip->window=window;
        if(clip->observed)DeleteObject(clip->observed);
        clip->observed=NULL;
    }
    ReleaseSRWLockExclusive(&clip->lock);
    return DD_OK;
}
static IDirectDrawClipperVtbl methods={query,add_ref,release,get_list,get_window,initialize,list_changed,set_list,set_window};

static HRESULT create_clipper(DWORD flags,IDirectDrawClipper **output,IUnknown *outer,BOOL initialized) {
    if(!output)return DDERR_INVALIDPARAMS;
    *output=NULL;
    if(outer)return CLASS_E_NOAGGREGATION;
    if(flags)return DDERR_INVALIDPARAMS;
    Clipper *clip=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*clip));
    if(!clip)return DDERR_OUTOFMEMORY;
    clip->iface.lpVtbl=&methods;
    clip->refs=1;
    clip->initialized=initialized;
    *output=&clip->iface;
    InterlockedIncrement(&ddraw_objects);
    return DD_OK;
}

HRESULT WINAPI DirectDrawCreateClipper(DWORD flags,IDirectDrawClipper **output,IUnknown *outer) {
    return create_clipper(flags,output,outer,TRUE);
}

#include "guest_ddraw_surface.inc"
